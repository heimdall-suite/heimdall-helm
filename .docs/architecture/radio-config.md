# Radio config protocol

Status: **design, for review** ([#76](https://github.com/heimdall-suite/heimdall-helm/issues/76)).
Nothing below is built. On the bench (2026-12-06), CRSF frames 0x7A/0x7B
crossed ExpressLRS 3.6.0 in both directions; that is all this page
rests on so far.

Goal: change Helm's settings from the radio, with no computer. The
firmware speaks **one protocol**, whatever the radio and whatever the
link. A new radio means new Lua scripts. A new link means one small
adapter in the firmware. Neither one touches the protocol.

Helm's own format. It borrows ideas from Betaflight's MSP over CRSF
and S.Port: a request/response pair, a start flag and a sequence number
for splitting a message into chunks. It copies no code, in the firmware
or in the Lua.

## Three layers

```mermaid
%%{init: {'theme': 'redux', 'look': 'neo'}}%%
flowchart LR
    LUA["Radio scripts<br/>(per radio)"] <-->|"frames"| LINK["Link adapter<br/>CRSF / S.Port"]
    LINK <-->|"chunks"| CORE["Protocol core<br/>chunking, dispatch"]
    CORE <-->|"calls"| SVC["Config service<br/>(the contract)"]
    SVC --> PARAMS["lib/params"]
```

| Layer | What it knows | Per what |
|---|---|---|
| **Config service** | What a radio can ask: info, settings, values, set, save. The contract every link supports | One, in `lib/` |
| **Protocol core** | Message layout, chunking, request ids, errors. Nothing about CRSF or S.Port | One, in `lib/` |
| **Link adapter** | How a chunk rides in its link's frames, and how big a chunk can be | One per link: CRSF, S.Port |
| **Radio scripts** | Screen, buttons, Lua memory, which link the radio has | One set per radio: X9D, GX15, maybe Zorro. Not in this repo |

## The contract

In C# terms, for review. The C version follows the same shape.

```csharp
// What every radio link must carry: chunks of bytes, both ways.
// CRSF and S.Port each implement this; the core never sees their frames.
interface IRadioLink
{
    string Name { get; }          // "crsf", "sport"
    int MaxChunk { get; }         // protocol bytes per frame, each way
    bool TrySend(ReadOnlySpan<byte> chunk);   // queue a reply chunk
    // The link calls core.OnChunk(this, chunk) for every chunk it receives.
}

// What every radio can ask Helm. All links support all of it;
// Optional members are announced in Info.Capabilities.
interface IRadioConfigService
{
    Info GetInfo();                                // protocol version, board, fw, setting count, capabilities, unsaved flag
    ParamMeta GetParamMeta(ushort id);             // name, kind, unit, flags, min, max, default, choices
    uint[] GetValues(ushort firstId, byte count);  // several values in one go
    ParamResult SetValue(ushort id, uint value);   // validated, applied in RAM, NOT saved
    ParamResult Save();                            // one flash write, on the user's confirm
    ParamResult Revert();                          // discard unsaved changes: reload the saved values from flash

    // Optional, by capability bit:
    ParamResult Reboot();                          // for settings flagged reboot-only
    ActionResult RunAction(byte action);           // e.g. imu.calibrate, as `cfg` has
}
```

Mapped to C as Helm already does it (`rx_driver_t` is the model): a link
is a struct of function pointers, and the service is a set of message
handlers in the core.

```c
typedef struct {
    char const *name;
    uint8_t max_chunk;
    bool (*send_chunk)(uint8_t const *data, uint8_t len);
} radio_link_t;

/* Called by a link for every chunk it receives. Copies it into the
   core's queue and returns; never blocks the caller. */
void radio_cfg_on_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len);
```

### Rules every link and the core follow

- **The radio asks, Helm answers.** One request at a time. Helm never
  sends anything unasked. If no answer arrives, the radio retries
  after a timeout, so a lost chunk costs one retry.
- **Settings are numbered by `ParamId`.** These numbers are append-only
  already (#69), so a radio script and a newer firmware still agree on
  them. Names come from `GetParamMeta` and are only for showing.
- **Every write goes through `lib/params`' checks,** exactly like
  `cfg set`. The radio, the CLI and the configurator accept exactly the
  same values. Results are the `ParamResult` numbers.
- **Set and save are separate.** `SetValue` changes the value in RAM,
  and live settings take effect at once. Only `Save` writes flash. A
  script saves when the user confirms, not on every encoder tick.
  `Revert` reads the saved values back from flash, and live settings
  snap back at once. A reboot without `Save` loses the changes too.
- **Helm says when there are unsaved changes.** `Info`'s reply has an
  unsaved flag: set by any `SetValue` that changed a value, cleared by
  `Save` and `Revert`. A script can show it and warn before the user
  leaves the screen. One bit; Helm keeps no list of what changed.
- **The core runs in its own task.** A link only queues the chunk. A
  CRSF chunk arrives in the RX task, which drives the servo chain. A
  save takes about a second on matek_h743 and stalls everything on
  afroflight32 (single flash bank), so it must never run in that task.
- **Little-endian**, like the S.Port trim push today.

## Message format

A message is cut into chunks of at most `MaxChunk` bytes. Each chunk
starts with one byte:

| Bit | Meaning |
|---|---|
| 7 | First chunk of a message |
| 6-4 | Reserved, 0 |
| 3-0 | Sequence number, +1 per chunk, wraps at 16 |

A gap in the sequence drops the message. The first chunk then carries
the message header:

| Byte | Field |
|---|---|
| 0 | Protocol version (1) |
| 1 | Message type: request types, and the same number with bit 7 set for a reply |
| 2 | Request id: chosen by the radio, copied into the reply, so a late reply to an old request is recognised |
| 3 | Body length in bytes, at most 255 |
| 4.. | Body, continued in later chunks |

A reply's body starts with a status byte: a `ParamResult`, or a protocol
error (unknown type, bad length, busy, not allowed now). Its exact
numbers get settled when this is built.

| Type | Request body | Reply body |
|---|---|---|
| 0x01 Info | none | version, capabilities (bits), flags (bit 0: unsaved changes), setting count, max message length, board name, fw version |
| 0x02 ParamMeta | id | id, kind, unit, flags, min, max, default, name, choices |
| 0x03 GetValues | first id, count | the values |
| 0x04 SetValue | id, value | result |
| 0x05 Save | none | result |
| 0x06 Revert | none | result; the saved values are back in RAM |
| 0x10 Reboot | none | result, then the reboot |
| 0x11 RunAction | action | result code |

## The links

### CRSF

- Frames 0x7A (request) and 0x7C (write) from the radio, 0x7B back,
  extended header with addresses 0xEA to 0xC8 and back. These types are
  CRSF protocol, and they're what ExpressLRS was seen to carry. Helm's
  chunk is the payload after the two address bytes.
- `MaxChunk`: a CRSF frame holds 64 bytes, which leaves up to 58 for
  us. How much ExpressLRS passes in one go is still to measure; until
  then, assume less.
- Replies go out through the CRSF telemetry task, which owns the TX
  line: one frame per 50 ms slot, in place of a telemetry frame.
- Lua: `crossfireTelemetryPush` / `crossfireTelemetryPop`.

### S.Port

- Requests from the radio ride `sportTelemetryPush` on physical ID 0x0D,
  as the trim push (#42) does today. Replies go out when the receiver
  polls that ID. One frame has a frame ID plus 6 bytes, so `MaxChunk`
  is 6.
- A Helm frame ID, separate from the trim push's 0x50, so both work
  side by side until the radio scripts move over.
- Lua: `sportTelemetryPush` / `sportTelemetryPop`.

Small chunks make S.Port slow (an Info reply is several polls of about
12 ms each), but it stays usable for a settings screen.

## Per radio

The firmware has no per-radio code. Each radio's scripts decide:

- which link they speak (the X9D S.Port, the GX15 CRSF)
- which screens they show: generic ones driven by `ParamMeta`, and
  purpose-built ones (trim, mapping) on top
- how much they cache, within the radio's Lua memory

`Info` tells a script what this firmware supports, so an old script on a
new firmware, or the other way round, can tell.

## Open questions

1. **Saving or configuring while driving.** The owner's rule is
   "never save parameters or configure while driving", but Helm has no
   armed state yet. Options: refuse `Save` and reboot-only settings while
   the throttle output is off idle, or while the receiver has a link;
   or wait for an armed state. Today's trim push only allows trim, for
   the same reason.
2. **Which settings the radio may change.** All of them, as the CLI
   can? Or a flag per setting (`radio-writable`), so a stray message
   can't change the receiver protocol? The current trim-only rule is
   the narrow end.
3. **`params` needs a split** between set-in-RAM and save. Today every
   checked setter saves at once. `cfg set` and the trim push keep their
   save-on-set behaviour unless we change them too.
4. **CRSF chunk size** through ExpressLRS (above).
5. **Does the S.Port reply ride the push ID's polls** with every FrSky
   receiver in use? Test with the X9D.
