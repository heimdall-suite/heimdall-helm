/* PC tests for lib/cli/cfg_stream.c (#71): parsing `cfg stream`, the rate
   clamp, all-or-nothing errors, line timing and the keepalive that stops
   a stream whose client went away. */
#include "cfg_stream.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static void test_parse(void) {
    CfgStream s;
    cfg_stream_reset(&s);
    char bad[16] = "";

    check("rc,out 20: ok", cfg_stream_apply(&s, "rc,out 20", 0, bad, sizeof(bad)) == CFG_STREAM_OK);
    check("rc and out at 20, telem off", s.hz[CFG_GROUP_RC] == 20 && s.hz[CFG_GROUP_OUT] == 20 && s.hz[CFG_GROUP_TELEM] == 0);

    check("telem 2: ok", cfg_stream_apply(&s, "telem 2", 0, bad, sizeof(bad)) == CFG_STREAM_OK);
    check("other groups keep their rate", s.hz[CFG_GROUP_RC] == 20 && s.hz[CFG_GROUP_TELEM] == 2);

    check("rc 100: clamped to 25", cfg_stream_apply(&s, "rc 100", 0, bad, sizeof(bad)) == CFG_STREAM_OK &&
                                       s.hz[CFG_GROUP_RC] == CFG_STREAM_MAX_HZ);
    check("out 0: stops out", cfg_stream_apply(&s, "out 0", 0, bad, sizeof(bad)) == CFG_STREAM_OK && s.hz[CFG_GROUP_OUT] == 0);

    check("rc,link 5: unknown group", cfg_stream_apply(&s, "rc,link 5", 0, bad, sizeof(bad)) == CFG_STREAM_ERR_GROUP);
    check("the bad name is reported", strcmp(bad, "link") == 0);
    check("nothing changed on the error", s.hz[CFG_GROUP_RC] == CFG_STREAM_MAX_HZ);

    check("no rate: format", cfg_stream_apply(&s, "rc", 0, bad, sizeof(bad)) == CFG_STREAM_ERR_FORMAT);
    check("rate not a number: format", cfg_stream_apply(&s, "rc fast", 0, bad, sizeof(bad)) == CFG_STREAM_ERR_FORMAT);
    check("negative rate: format", cfg_stream_apply(&s, "rc -5", 0, bad, sizeof(bad)) == CFG_STREAM_ERR_FORMAT);

    check("off: everything stops", cfg_stream_apply(&s, "off", 0, bad, sizeof(bad)) == CFG_STREAM_OK &&
                                        s.hz[CFG_GROUP_RC] == 0 && s.hz[CFG_GROUP_TELEM] == 0);
}

static void test_timing(void) {
    CfgStream s;
    cfg_stream_reset(&s);
    char bad[16];
    cfg_stream_apply(&s, "rc 20", 1000, bad, sizeof(bad));

    int lines = 0;
    for (uint32_t t = 1000; t < 2000; t += 10) { /* the shell polls every 10 ms */
        lines += cfg_stream_due(&s, CFG_GROUP_RC, t) ? 1 : 0;
    }
    check("20 Hz over one second: 20 lines", lines == 20);
    check("telem off: never due", !cfg_stream_due(&s, CFG_GROUP_TELEM, 5000));

    /* A command that blocked for a second: one line, then back on the beat. */
    lines = 0;
    for (uint32_t t = 3000; t < 3100; t += 10) {
        lines += cfg_stream_due(&s, CFG_GROUP_RC, t) ? 1 : 0;
    }
    check("after a stall: no burst (2 lines in 100 ms)", lines == 2);

    /* Tick counter wrapping around. */
    cfg_stream_apply(&s, "rc 10", 0xFFFFFFF0U, bad, sizeof(bad));
    check("due at once", cfg_stream_due(&s, CFG_GROUP_RC, 0xFFFFFFF0U));
    check("not again 50 ms later, across the wrap", !cfg_stream_due(&s, CFG_GROUP_RC, 0x00000022U));
    check("again 100 ms later", cfg_stream_due(&s, CFG_GROUP_RC, 0x00000054U));
}

static void test_keepalive(void) {
    CfgStream s;
    cfg_stream_reset(&s);
    char bad[16];
    check("no session: never expires", !cfg_stream_expired(&s, 100000));

    cfg_stream_touch(&s, 1000);
    cfg_stream_apply(&s, "rc,telem 5", 1000, bad, sizeof(bad));
    check("within the keepalive: still on", !cfg_stream_expired(&s, 1000 + CFG_KEEPALIVE_MS));
    cfg_stream_touch(&s, 2500); /* a ping */
    check("a ping extends it", !cfg_stream_expired(&s, 4000));
    check("no command for longer: expires once", cfg_stream_expired(&s, 2500 + CFG_KEEPALIVE_MS + 1));
    check("every rate is 0 after", s.hz[CFG_GROUP_RC] == 0 && s.hz[CFG_GROUP_TELEM] == 0);
    check("and it reports that only once", !cfg_stream_expired(&s, 9000));
}

int main(void) {
    test_parse();
    test_timing();
    test_keepalive();
    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
