// Host tests for the core 1 -> core 0 seqlock (bt_shared.h). Single-threaded: checks the protocol, not the race.
#include <stdio.h>
#include <string.h>

#include "bt_shared.h"

static int checks, failures;

#define EXPECT(cond, ...)                                                                                              \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failures++;                                                                                                \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fprintf(stderr, "\n");                                                                                     \
        }                                                                                                              \
    } while (0)

int main(void) {
    bt_shared_t shared, in, out;
    memset(&shared, 0, sizeof(shared));
    memset(&in, 0, sizeof(in));
    in.seq = 99;  // ignored by the writer
    in.input = (procon_input_t){0x123456, 0x001, 0x002, 0x003, 0x004};
    in.connected = 1;
    in.pairing = 0;
    in.heartbeat = 77;
    bt_shared_write(&shared, &in);
    EXPECT(shared.seq == 2, "writer leaves seq even, advanced by 2 (%u)", (unsigned)shared.seq);

    bt_shared_read(&shared, &out);
    EXPECT(out.seq == 2, "reader copies the even seq");
    EXPECT(memcmp(&out.input, &in.input, sizeof(in.input)) == 0 && out.connected == 1 && out.pairing == 0 &&
               out.heartbeat == 77,
           "reader sees the written state");

    in.heartbeat = 78;
    in.pairing = 1;
    bt_shared_write(&shared, &in);
    bt_shared_read(&shared, &out);
    EXPECT(out.seq == 4 && out.heartbeat == 78 && out.pairing == 1, "second write");

    printf("bt_shared: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
