/* /dev/signallab: the live runtime's resource manager on QNX (docs/adr/009-qnx-device-and-privileges.md).
 *
 *   cat /dev/signallab/health          one line: state=normal|alarm|safe score=... rul_s=... steps=...
 *   cat /dev/signallab/status          JSON
 *   echo ack > /dev/signallab/ctl      acknowledge latched alarms, leave the safe state
 *   echo stop > /dev/signallab/ctl     end the run (outputs to their safe state)
 *
 * devctl() on any of the paths, from C:
 *
 *   int fd = open(SIGNALLAB_DEVICE "/status", O_RDONLY);
 *   struct signallab_status s;
 *   devctl(fd, DCMD_SIGNALLAB_STATUS, &s, sizeof s, NULL);
 *   devctl(fd, DCMD_SIGNALLAB_ACK, NULL, 0, NULL);
 *   struct signallab_set t = {"alarm", "threshold", 6.5};  devctl(fd, DCMD_SIGNALLAB_SET, &t, sizeof t, NULL);
 *
 * Plain C, so any QNX program can include it.
 */
#ifndef SIGNALLAB_QNX_DEVICE_H
#define SIGNALLAB_QNX_DEVICE_H

#include <stdint.h>

#define SIGNALLAB_DEVICE "/dev/signallab"

/* Values of signallab_status.state */
#define SIGNALLAB_STATE_NORMAL 0
#define SIGNALLAB_STATE_ALARM 1
#define SIGNALLAB_STATE_SAFE 2

struct signallab_status {
    uint32_t version;          /* 1 */
    int32_t state;             /* SIGNALLAB_STATE_* */
    int32_t maintenance_due;   /* 1 when the RUL block says so */
    int32_t priority;          /* SCHED_FIFO priority of the real-time loop */
    uint64_t steps;
    uint64_t deadline_misses;
    double t_s;                /* run time */
    double period_s;           /* step period */
    double score;              /* the value watched by the first alarm block (NaN if none) */
    double rul_s;              /* remaining useful life (NaN if no RUL block) */
    double loop_us;            /* processing time of the last step */
    double loop_max_us;        /* longest processing time so far */
    int32_t uid;               /* the runtime's user after dropping privileges */
    int32_t reserved;
    char pipeline[64];
    char safe_cause[64];       /* empty while not in the safe state */
};

/* DCMD_SIGNALLAB_SET: change a tunable block parameter of the running pipeline (e.g. a
 * threshold) without redeploying. In: block, param, value. Out: ok (1/0) and the reason. */
struct signallab_set {
    char block[48];
    char param[48];
    double value;
    int32_t ok;
    char error[124];
};

#if defined(__QNX__)
#include <devctl.h>
#define DCMD_SIGNALLAB_STATUS __DIOF(_DCMD_MISC, 0x5341, struct signallab_status)
#define DCMD_SIGNALLAB_ACK __DION(_DCMD_MISC, 0x5342)
#define DCMD_SIGNALLAB_STOP __DION(_DCMD_MISC, 0x5343)
#define DCMD_SIGNALLAB_SET __DIOTF(_DCMD_MISC, 0x5344, struct signallab_set)
#endif

#endif /* SIGNALLAB_QNX_DEVICE_H */
