#ifndef HELM_CFG_LIVE_H
#define HELM_CFG_LIVE_H

#include <stdbool.h>

/* Live values for `cfg` clients (#71): `cfg mode`, `cfg fields`,
   `cfg stream`, `cfg ping`, and the rc/out/telem lines. Runs in the CLI
   task only: lines go out from the shell's poll hook, between commands.
   Documented in .docs/cli.md, "Live values". */

/* Hooks the stream into the shell. Call once, after shell_init(). */
void cfg_live_init(void);

/* Every `cfg` command, before handling it: keeps the session alive. */
void cfg_live_touch(void);

/* `cfg info`'s ,"stream":[...]: the groups this board streams. */
void cfg_live_print_info(void);

/* Handles mode/fields/stream/ping; false if args is none of them. */
bool cfg_live_command(char const *args);

#endif /* HELM_CFG_LIVE_H */
