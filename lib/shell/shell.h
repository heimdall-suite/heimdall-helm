#ifndef HELM_SHELL_H
#define HELM_SHELL_H

#include <stdbool.h>
#include <stdint.h>

/* Line-based command console, independent of hardware: bytes in and out
   through function pointers given at init. lib/cli wires it to
   lib/usb_cdc. */

typedef uint32_t (*ShellReadFn)(uint8_t *buf, uint32_t maxLen);
typedef void (*ShellWriteFn)(const uint8_t *buf, uint32_t len);

/* args points into the parsed line, at the first character after the
   command word (or "" if none) -- valid only for the duration of the
   handler call. */
typedef void (*ShellCommandHandler)(const char *args);

#define SHELL_MAX_COMMANDS 16
#define SHELL_MAX_LINE_LEN 64

/* Resets the command table and registers the built-in `help` command.
   Call once before any shell_register()/shell_task() call. */
void shell_init(ShellReadFn readFn, ShellWriteFn writeFn);

/* Registers a command; false if the table is full. Check it: in
   aoa-boat-controller an unchecked version once dropped a command
   silently. */
bool shell_register(const char *name, const char *help, ShellCommandHandler handler);

/* Writes a NUL-terminated string to the console. */
void shell_print(const char *str);

/* Echo of typed input, on by default. `cfg mode` turns it off while a
   client is connected (#71), so its replies come back clean. */
void shell_set_echo(bool on);

/* Called on every pass of shell_task's loop (at least every 10 ms), from
   the shell's own task, so what it prints never lands inside a command's
   output. `cfg stream` sends from here (#71). NULL for none. */
typedef void (*ShellPollFn)(void);
void shell_set_poll(ShellPollFn fn);

/* FreeRTOS task entry point -- polls the transport, echoes input, and
   dispatches complete lines. Create with xTaskCreate() after shell_init()
   and every shell_register() call. Never returns. */
void shell_task(void *arg);

#endif /* HELM_SHELL_H */
