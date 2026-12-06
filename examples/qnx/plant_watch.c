/* plant_watch: your own QNX program that watches SignalLab's running loop (codelab part 4).
 *
 * The loop serves /dev/signallab as a QNX resource manager. This program is a separate process:
 * open() and devctl() on that path are QNX messages to the loop's resource manager, and the reply
 * fills a struct signallab_status. It prints a line each time the state changes.
 *
 * Build on Windows, in a QNX SDP 8.0 command prompt (qnxsdp-env.bat), in the repository folder:
 *   qcc -Vgcc_ntox86_64 -Wall -I include -o plant_watch examples/qnx/plant_watch.c
 * Run on the target while a pipeline is live:
 *   ./plant_watch [interval_ms]
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "signallab/qnx_device.h"

static const char* state_name(int state) {
    if (state == SIGNALLAB_STATE_ALARM) return "ALARM";
    if (state == SIGNALLAB_STATE_SAFE) return "SAFE STATE";
    return "normal";
}

int main(int argc, char** argv) {
    const int every_ms = argc > 1 ? atoi(argv[1]) : 500;

    /* open(): the path is served by the loop's resource manager, so this is a QNX message */
    const int fd = open(SIGNALLAB_DEVICE "/status", O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "plant_watch: %s/status: %s (is a pipeline live?)\n", SIGNALLAB_DEVICE, strerror(errno));
        return 1;
    }
    printf("watching %s every %d ms\n", SIGNALLAB_DEVICE, every_ms);

    int last = -1;
    for (;;) {
        struct signallab_status s;
        /* devctl(): one more message; the loop's resource manager replies with its status */
        const int rc = devctl(fd, DCMD_SIGNALLAB_STATUS, &s, sizeof s, NULL);
        if (rc != EOK) {
            printf("the run has ended (%s)\n", strerror(rc));
            break;
        }
        if (s.state != last) {
            printf("%7.1f s  %-10s  %s", s.t_s, state_name(s.state), s.pipeline);
            if (!isnan(s.score)) printf("  value %.3g", s.score);
            if (s.safe_cause[0]) printf("  (%s)", s.safe_cause);
            printf("\n");
            fflush(stdout);
            last = s.state;
        }
        usleep((useconds_t)every_ms * 1000u);
    }
    close(fd);
    return 0;
}
