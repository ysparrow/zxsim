/* state.c - save states (.nesstate). Not implemented yet. */
#include <stdio.h>
#include "nes_internal.h"

static int unsupported(char *err, size_t errlen)
{
    if (err && errlen) snprintf(err, errlen, "save states are not implemented yet");
    return 0;
}

size_t nes_machine_save_state(NESMachine *m, const NESStateMeta *meta, uint8_t *out, size_t cap)
{
    (void)m; (void)meta; (void)out; (void)cap;
    return 0;
}

int nes_machine_load_state(NESMachine *m, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    (void)m; (void)data; (void)len;
    return unsupported(err, errlen);
}

int nes_state_read_info(const uint8_t *data, size_t len, NESStateInfo *info, char *err, size_t errlen)
{
    (void)data; (void)len; (void)info;
    return unsupported(err, errlen);
}
