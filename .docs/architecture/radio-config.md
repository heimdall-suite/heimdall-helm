# Radio config protocol

Status: **built, bench-tested on both links** ([#76](https://github.com/heimdall-suite/heimdall-helm/issues/76)).
Set then save is in `lib/params` (#149). The protocol core, the radio
config task and the link adapters are in `lib/radio_cfg/`,
`lib/rx/crsf.c`, `lib/telemetry/crsf_telemetry.c` and
`lib/telemetry/sport.c`, on matek_h743 (S.Port) and nexus_xr (CRSF)
(`HELM_FEATURE_RADIO_CFG`). On the bench (2026-12-07), a test script
(`tools/radio-test/hcfgtest.lua`) ran every v1 message from a GX15 over
ExpressLRS to nexus_xr and from an X9D over S.Port to matek_h743
([timings below](#measured)). The radio's settings screens: the X9D's
is tested on the PC and on the bench (`tools/radio/x9d/`,
[below](#per-radio); X9D, EdgeTX 2.11.6, matek_h743, 2026-12-08); the
GX15's too (`tools/radio/gx15/`; nexus_xr, 2026-12-08).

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
| **Radio scripts** | Screen, buttons, Lua memory, which link the radio has | One set per radio: X9D, GX15, maybe Zorro. In `tools/radio/<radio>/` |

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
    ActionResult RunAction(byte action);           // e.g. the compass calibration (#180)
    ActionStatus GetActionStatus(byte group);      // how a running action is doing
}
```

In C (`lib/radio_cfg/radio_cfg.h`), the service is a set of message
handlers in the core, and a link is a name and a chunk size. A link
doesn't push replies: it pulls the next chunk when its own link has room
for one (a CRSF telemetry slot, an S.Port poll), so the core needs no
queue of outgoing chunks.

```c
typedef struct {
    char const *name;   /* "crsf", "sport" */
    uint8_t max_chunk;  /* the chunk byte included: 6 on S.Port */
} radio_link_t;

/* Every chunk a link receives. Run in the radio config task. */
void radio_cfg_handle_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len);

/* The next reply chunk for this link, or 0 when there is none. */
uint8_t radio_cfg_take_chunk(radio_link_t const *link, uint8_t *out);

/* What a link's own task calls instead of radio_cfg_handle_chunk():
   copies the chunk into the radio config task's queue and returns. */
bool radio_cfg_queue_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len);
```

### Rules every link and the core follow

- **The radio asks, Helm answers.** One request at a time. Helm never
  sends anything unasked. If no answer arrives, the radio retries
  after a timeout, so a lost chunk costs one retry. The timeout runs
  from the last chunk the radio heard, not from the request: a long
  reply over S.Port takes about 2 s and is still arriving.
- **A retry never does the work twice.** A retry resends the same
  request id and body; a new request takes the next id. Helm keeps the
  last request's id and its reply. The same id again gets that reply
  resent, and `Save`, `RunAction` or `Reboot` don't run a second time.
  "The same" means byte for byte, from the same link. A retry that
  arrives while that request is still running (a save takes about a
  second) waits its turn in the task, then gets the reply. One
  remembered request is enough, because only one is ever outstanding.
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
- **One set of pending changes for the whole board, from every
  writer** (decided 2026-12-06). The radio, `cfg set` and the CLI's
  `set` all set in RAM; none of them saves by itself. A
  save from any of them (the radio's `Save`, `cfg save`, the CLI's
  `save`) saves all pending changes, and a revert from any of them
  drops them all. Like one `DbContext` for the board. Built in #149:
  `param_save()`, `param_revert()` and `param_unsaved()` in
  `lib/params`, and `param save`/`revert`, `cfg save`/`revert` on the
  CLI; the configurator gets a Save button for it.
- **Helm says when there are unsaved changes.** `Info`'s reply has an
  unsaved flag: set by any write that changed a value, from any writer,
  cleared by a save or revert. `cfg` reports the same flag, so the
  radio and the configurator both see it. A script can show it and warn
  before the user leaves the screen. One bit; Helm keeps no list of
  what changed.
- **No edits while driving is the user's rule, not a firmware check**
  (decided 2026-12-06). Helm gets no armed state: the nitro engines are
  started by hand, and arming doesn't fit these boats. Helm doesn't
  refuse a write because the boat might be moving. A script may remind
  the user.
- **The core runs in its own task.** A link only queues the chunk. A
  CRSF chunk arrives in the RX task, which drives the servo chain. A
  save takes about a second on matek_h743 and stalls everything on
  afroflight32 (single flash bank), so it must never run in that task.
- **The radio may change every setting except those that can cut it
  off** (decided 2026-12-07). A setting that the radio's own link
  depends on carries a "not from the radio" flag in `lib/params`:
  `input.source`, `input.port`, `input.protocol`, and the telemetry
  port settings S.Port replies travel on. Set wrongly from the radio,
  they'd lose the link needed to fix them; the CLI and the configurator
  can still change them. `SetValue` on one is refused. `ParamMeta`
  carries the flag, so a script shows the setting read-only. A deny
  flag rather than an allow flag: a new setting is writable from the
  radio unless it joins this short list. A stray message isn't the
  worry: the chunk header, protocol version and request id keep
  garbage out.
- **This replaces the S.Port trim push** (#42, decided 2026-12-07).
  That push set and saved one trim setting per frame, with no reply,
  and no radio script ever sent it. Trimming from the radio becomes
  `SetValue` then `Save`, on CRSF and S.Port alike. The push's frame
  ID 0x50 and its trim-only rule are gone (#76).
- **Little-endian**, as the trim push was.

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

A reply's body starts with a status byte: a `ParamResult` (below 0x80:
0 ok, 1 range ... 10 busy, as in `.docs/cli.md`), or a protocol error:

| Status | Meaning |
|---|---|
| 0x80 | Unknown type |
| 0x81 | Bad length: the body doesn't fit the type, or a read too large |
| 0x82 | Not from the radio: the setting carries `PARAM_FLAG_NO_RADIO` |
| 0x83 | Bad version: the request's protocol version isn't 1 |
| 0x84 | Too big: the reply wouldn't fit 255 bytes (a firmware bug) |
| 0x85 | Unknown action: an action or status group this firmware doesn't have |

A reply whose status isn't ok has nothing after the status byte.

Field widths are in brackets: u8, u16, u32 (little-endian, as above),
and `str`. A `str` is one length byte followed by that many bytes of
ASCII, no terminator; length 0 is an empty string. So two strings in a
row parse without guessing.

| Type | Request body | Reply body, after the status byte |
|---|---|---|
| 0x01 Info | none | version (u8), capabilities (u8, bits: 0 Reboot (not yet), 1 RunAction and ActionStatus, set on boards with a compass port), flags (u8, bit 0: unsaved changes), setting count (u16), max message length (u8), UART ports (u16), I2C ports (u16), board name (str), fw version (str) |
| 0x02 ParamMeta | id (u16) | id (u16), type (u8: 0 u32, 1 i32), kind (u8), unit (u8), flags (u8), min (u32), max (u32), default (u32), name (str), choices (str) |
| 0x03 GetValues | first id (u16), count (u8) | first id (u16), count (u8), the values (u32 each) |
| 0x04 SetValue | id (u16), value (u32) | nothing more |
| 0x05 Save | none | nothing more |
| 0x06 Revert | none | nothing more; the saved values are back in RAM |
| 0x10 Reboot | none | nothing more, then the reboot |
| 0x11 RunAction | action (u8) | result (u8) |
| 0x12 ActionStatus | group (u8) | group (u8), then the group's record |

**Actions** (#180, `lib/radio_cfg/radio_cfg_actions.h`). RunAction
starts or finishes something that takes the user's hands, the compass
calibration first: the radio starts it, polls ActionStatus while the user
turns the boat, then finishes it. RunAction's status is ok unless the
action is unknown; what the action itself made of it is the result byte.
A retried RunAction gets its reply again and doesn't run twice, as Save.
What an action sets is unsaved, as any other change: the script saves
when the user confirms.

| Action | What | Result |
|---|---|---|
| 0x01 / 0x02 / 0x03 | Compass calibration: start, finish, cancel (`mag calibrate`) | 0 ok, 1 too few samples, 2 not turned every way, 3 not the Earth's field, 4 poor fit (steel near?), 5 busy |
| 0x04 / 0x05 / 0x06 | Flat turn after it: start, finish, cancel (`mag level`) | as above, and 6 not calibrated yet |

Group 0x01, the compass: state (u8: 0 idle, 1 calibrating, 2 calibration
timed out, 3 flat turn, 4 flat turn timed out), flags (u8: 0x01 compass
found, 0x02 calibrated, 0x04 heading valid, 0x08 the running one has a
fit), then in tenths: field total (u16, uT), heading (u16, degrees), and
samples (u16), outliers left out (u16), coverage (u8, %), sectors (u32:
24 bits while calibrating, 12 in the flat turn, as `mag calibrate
status`'s `cells`), radius (u16, tenths uT), residual (u16, tenths %),
vertical spread (u16, tenths uT, the flat turn). 21 bytes: five S.Port
chunks, about 0.2 s.

`kind`, `unit` and the flag bits are `lib/params`' own numbers
(`ParamKind`, `ParamUnit`, `PARAM_FLAG_*`), so the radio and `cfg` read
the same thing. `choices` is `lib/params`' choice string as it stands,
`"0=hold,1=no pulses,2=value"`: value=label pairs, comma-separated, empty
for a setting that isn't a list. The longest today, `out<N>.src`, is
about 140 bytes. A PC test checks that every setting's `ParamMeta` reply
fits 255 bytes, so a new setting that doesn't fit fails the tests, not a
radio screen.

**Ports** (kind PORT: `gps.port`, `mag.port`, `input.port`,
`telemetry.port`) have no choice string. Their value is a port index,
0 for A, 1 for B and so on, and 0xFF for none (`PARAM_PORT_UNSET`).
`Info` carries the board's ports as two bit masks, bit 0 = port A (u16:
boards have up to nine letters, A to I): one
for UART ports, one for I2C ports, as `cfg info` lists them. For a port
setting, `ParamMeta`'s min holds its transport (0 UART, 1 I2C), so a
script offers that mask's letters plus "none", with no per-board table.
Firmware still checks every port write (exists, not claimed), as today.

Every value, and a setting's min, max and default, travels as 4 bytes,
as `lib/params` stores it: an i32 setting (the IMU offsets, #75) in
two's complement. The `type` from `ParamMeta` tells a script how to read
them. Without it, a negative offset would show as a huge number.

`GetValues` returns at most as many values as fit one reply: the body
limit of 255 bytes, less status (1), first id (2) and count (1),
leaves 251 bytes: 62 values. A larger count, or one past the last setting, is refused with "bad
length" rather than cut short.

## The links

### CRSF

- Frames 0x7A (request) and 0x7C (write) from the radio, 0x7B back,
  extended header with addresses 0xEA to 0xC8 and back. These types are
  CRSF protocol, and they're what ExpressLRS was seen to carry. Helm's
  chunk is the payload after the two address bytes.
- `MaxChunk`: 58. A CRSF frame holds 64 bytes, which leaves 58 after
  the two addresses, and ExpressLRS 3.x passed whole 58-byte chunks on
  the bench (GX15, 333 Hz Full, telemetry ratio 1:8). Requests are at
  most 11 bytes.
- `crsf.c` queues a request chunk from the RX task. Replies go out
  through the CRSF telemetry task, which owns the TX line: one chunk
  per 50 ms slot, in place of a telemetry frame.
- Lua: `crossfireTelemetryPush(0x7A, {0xC8, 0xEA, chunk...})` /
  `crossfireTelemetryPop()`, whose data starts 0xEA, 0xC8.

### S.Port

- Requests from the radio ride `sportTelemetryPush` on physical ID 0x0D
  with frame ID 0x60, Helm's own. One frame has a frame ID plus 6
  bytes, so `MaxChunk` is 6: in Lua, the data ID is chunk bytes 1-2 and
  the value bytes 3-6, little-endian.
- Replies go out when the receiver polls Helm's own ID, 0x1B, in place
  of a telemetry value, as Betaflight answers MSP. A short last chunk is
  padded with zeros. That ID already gets about half of all polls.
- Replies use frame ID 0x32: EdgeTX hands `sportTelemetryPop` only
  frames with that ID (and DIY-stream data), and drops any other ID
  before Lua sees it
  ([frsky_sport.cpp](https://github.com/EdgeTX/edgetx/blob/bba5f762bf05b948d2f44b110eba100763b19b59/radio/src/telemetry/frsky_sport.cpp#L427-L433)).
  The 6 bytes after it are Helm's own chunk, as on CRSF. The trim
  push's 0x50 is retired.
- Lua: `sportTelemetryPush` / `sportTelemetryPop`.
- `diag sport` counts chunks in and out (`cfg_in`, `cfg_out`).

### Measured

2026-12-07, `tools/radio-test/hcfgtest.lua`, the time from request to
whole reply:

| | GX15, ExpressLRS, nexus_xr | X9D, S.Port, matek_h743 |
|---|---|---|
| Info (about 35 bytes) | 40-170 ms | 950 ms |
| ParamMeta `out0.src` (160 bytes) | 250 ms | 1.5 s |
| GetValues, 62 values (256 bytes) | 330 ms | 2.0 s |
| SetValue, Revert, Save | 100-140 ms | 160-830 ms |

S.Port moves a 6-byte chunk about every 40 ms: slow, but usable for a
settings screen that caches what it read. The first run on the GX15,
right after the radio came off USB storage mode, got no Info reply in
three tries: the radio had lost its telemetry downlink while the
receiver still got channels (no failsafe), and only a reboot of the
radio brought it back. Every run after that was clean. A radio script
should check for telemetry before it asks, and say so when there is
none, rather than retry into a dead downlink.

## Per radio

The firmware has no per-radio code. Each radio's scripts decide:

- which link they speak (the X9D S.Port, the GX15 CRSF)
- which screens they show: generic ones driven by `ParamMeta`, and
  purpose-built ones (trim, mapping) on top
- how much they cache, within the radio's Lua memory

`Info` tells a script what this firmware supports, so an old script on a
new firmware, or the other way round, can tell.

The scripts live in this repo, in `tools/radio/<radio>/`, laid out as on
the radio's SD card: a protocol change and its screens go in one PR.
`tests/radio/run_lua.py` runs them on the PC in a fake EdgeTX, against
the real core and settings store (`tests/radio/helm_sim.c`), over both
links ([CI](../ci.md)).

**X9D** (`tools/radio/x9d/SCRIPTS/TOOLS/helm.lua`, a tool script, and
its parts in `HELM/`): generic, driven by `ParamMeta`, so a new setting
needs no script change.
- In parts, loaded by a small `helm.lua`: as one 22 KB file the X9D
  ran out of memory compiling it, and with every part loaded it ran out
  reading the settings (about 48 KB in use). So the parts load in two
  phases: reading (link, SD card list, loading) and menu (link, SD card
  list, screens, editing). The PC test checks each part's compile memory
  against `hcfgtest.lua`'s, which the X9D compiles, and prints the peak
  memory. EdgeTX's integers are 32 bits there: a u32 at 2^31 or above
  reads negative.
- Settings are grouped by the first part of their name (`out0.min`,
  `out0.fs` under `out0`); hidden ones aren't shown, "not from the
  radio" ones are shown read-only.
- The settings list is read once per firmware version and kept on the
  SD card (`HELM/helm_<board>.dat`): 87 `ParamMeta` requests take about a
  minute over S.Port. Memory never holds the whole list (the X9D ran out
  doing that): each description goes straight to the file, and opening a
  group reads only that group's back. Values are read at every start, 16 at a time over
  S.Port (a lost chunk costs the whole reply), 62 over CRSF.
- A change is a `SetValue` on ENTER; "Save changes" and "Drop changes"
  are on the main menu, each asked first; leaving with unsaved changes
  asks too. Nothing waits for the telemetry it needs: no telemetry, no
  request.
- Not yet: purpose-built screens (trim, mapping) and output labels from
  the board (`out0` rather than the silkscreen's `S1`; the protocol
  doesn't carry them).

**GX15** (`tools/radio/gx15/SCRIPTS/TOOLS/helm.lua` and `HELM/`; 480x320
colour touchscreen, internal ExpressLRS, EdgeTX 2.12 or later): the same
menu, groups and rules as the X9D's, drawn for its screen.
- CRSF only. Without the internal module on it says so and asks nothing.
- No memory tricks: every part loads at start, and the whole settings
  list stays in memory. The SD card list is the X9D's format, written in
  one go once complete, so a list cut short never lands there.
- Drawn with the UI blocks of
  [heimdall-radio](https://github.com/heimdall-suite/heimdall-radio),
  shared with the suite's other colour-radio scripts: `HELM/blocks.lua`
  is a copy pinned to the commit `HELM/BLOCKS.md` names, and the PC test
  checks it matches. The blocks draw with `lcd.*` in the radio theme's
  colours, not EdgeTX's LVGL widgets, so the PC test covers them. Rows
  are 36 px, big enough to tap; a tap on a row is the roller moving there
  and ENTER, "<" in the title is EXIT, dragging scrolls.
- Numbers are edited in place with the roller or the step buttons
  (-100 to +100, Cancel, Set) in the footer; choices (on/off, lists,
  ports) open a list to tap or roll through.
- The compass calibration (#180) is its own tool script,
  `helmcal.lua` ("Helm compass"), using the same `HELM/` parts: intro
  with the compass's field, then every direction (sector bar and the 24
  sectors as 6 faces of 4), finish, a level turn (12 bins of 30 deg),
  then the live heading to check against a phone, and Save or Drop. It
  reads ActionStatus every 0.5 s while a step is live; a button's
  request waits for the link, so the buttons work while it polls. The
  board decides whether a fit is good enough; the script shows why not.

## Open questions

None for v1. Settled on the bench (2026-12-07): CRSF chunks of 58 bytes
pass ExpressLRS, and S.Port replies go on Helm's own poll ID (0x1B),
not the push ID's.

Decided, all under the rules above: no armed state and no firmware
check against edits while driving, a rule for the user; one set of
pending changes for every writer, set then save (2026-12-06); every
setting writable from the radio except those that can cut it off, and
the trim push retired (2026-12-07). Options not taken: two copies of
the record (about 0.5 KB more RAM, too much for afroflight32), and
keeping save-on-set as it is.
