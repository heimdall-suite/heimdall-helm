#ifndef HELM_DIAG_H
#define HELM_DIAG_H

/* Bench diagnostics under one `diag` command, leaving the shell's
   16-command table for real commands. `args` is the text after `diag `.
   See .docs/cli.md. */
void diag_dispatch(const char *args);

#endif /* HELM_DIAG_H */
