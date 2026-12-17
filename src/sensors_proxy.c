#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>

#define LOG_TAG "Q25ProxFix"
#define ALOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define ALOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define ALOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define REAL_HAL_PATH   "/vendor/lib64/hw/sensors.mt6789.real.so"
#define HF_DEV_PATH     "/dev/hf_manager"
#define CONF_PATH       "/data/vendor/sensor/q25_prox.conf"
#define LIVE_STATUS_PATH "/data/vendor/sensor/q25_prox_live"
#define LIVE_STATUS_TMP  "/data/vendor/sensor/q25_prox_live.tmp"
#define WAKELOCK_NAME   "q25_prox_fix"

#define PROX_HANDLE   8
#define PROX_TYPE     8
#define META_TYPE     0

#define HARDWARE_MODULE_TAG 0x48574d54U /* 'HWMT' */
#define HARDWARE_DEVICE_TAG 0x48574454U /* 'HWDT' */

/* ---- Exact ARM64 Android Sensor HAL ABI structs ---- */

struct hw_module_t;
struct hw_device_t;
struct sensors_poll_device_1;

typedef struct hw_module_methods_t {
    int (*open)(const struct hw_module_t* module, const char* id,
                struct hw_device_t** device);
} hw_module_methods_t;

typedef struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    struct hw_module_methods_t* methods;
    void* dso;
    uint64_t reserved[25];
} hw_module_t;

typedef struct sensors_module_t {
    struct hw_module_t common;
    int (*get_sensors_list)(struct sensors_module_t* module, const void** list);
    int (*set_operation_mode)(unsigned int mode);
} sensors_module_t;

typedef struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t* module;
    uint64_t reserved[12];
    int (*close)(struct hw_device_t* device);
} hw_device_t;

typedef struct __attribute__((aligned(8))) sensors_event_t {
    int32_t version;
    int32_t sensor;
    int32_t type;
    int32_t reserved0;
    int64_t timestamp;
    union {
        float data[16];
        uint64_t data64[8];
    };
    uint32_t flags;
    int32_t reserved1[3];
} sensors_event_t;

typedef struct sensors_poll_device_1 {
    struct hw_device_t common;
    int (*activate)(struct sensors_poll_device_1* dev, int sensor_handle, int enabled);
    int (*setDelay)(struct sensors_poll_device_1* dev, int sensor_handle, int64_t sampling_period_ns);
    int (*poll)(struct sensors_poll_device_1* dev, sensors_event_t* data, int count);
    int (*batch)(struct sensors_poll_device_1* dev, int sensor_handle, int flags,
                 int64_t sampling_period_ns, int64_t max_report_latency_ns);
    int (*flush)(struct sensors_poll_device_1* dev, int sensor_handle);
    int (*inject_sensor_data)(struct sensors_poll_device_1* dev, const sensors_event_t* data);
    int (*register_direct_channel)(struct sensors_poll_device_1* dev, const void* mem, int channel_handle);
    int (*config_direct_report)(struct sensors_poll_device_1* dev, int sensor_handle,
                                int channel_handle, const void* config);
    void (*reserved_procs[5])(void);
} sensors_poll_device_1_t;

typedef struct __attribute__((packed)) hf_manager_cmd {
    uint8_t sensor_type;
    uint8_t action;
    uint8_t length;
    uint8_t padding;
    uint8_t data[48];
} hf_manager_cmd_t;

typedef struct __attribute__((packed)) hf_manager_event {
    int64_t timestamp;
    uint8_t sensor_type;
    uint8_t accuracy;
    uint8_t action;
    uint8_t padding;
    int32_t word[6];
    uint8_t raw[40];
} hf_manager_event_t;

_Static_assert(sizeof(hw_module_t) == 0xf8, "hw_module_t size mismatch");
_Static_assert(sizeof(sensors_module_t) == 0x108, "sensors_module_t size mismatch");
_Static_assert(offsetof(sensors_module_t, get_sensors_list) == 0xf8, "get_sensors_list offset mismatch");
_Static_assert(offsetof(sensors_module_t, set_operation_mode) == 0x100, "set_operation_mode offset mismatch");
_Static_assert(sizeof(hw_device_t) == 0x78, "hw_device_t size mismatch");
_Static_assert(offsetof(hw_device_t, close) == 0x70, "close offset mismatch");
_Static_assert(sizeof(sensors_poll_device_1_t) == 0xe0, "sensors_poll_device_1_t size mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, activate) == 0x78, "activate offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, setDelay) == 0x80, "setDelay offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, poll) == 0x88, "poll offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, batch) == 0x90, "batch offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, flush) == 0x98, "flush offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, inject_sensor_data) == 0xa0, "inject_sensor_data offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, register_direct_channel) == 0xa8, "register_direct_channel offset mismatch");
_Static_assert(offsetof(sensors_poll_device_1_t, config_direct_report) == 0xb0, "config_direct_report offset mismatch");
_Static_assert(sizeof(sensors_event_t) == 0x68, "sensors_event_t size mismatch");
_Static_assert(offsetof(sensors_event_t, timestamp) == 0x10, "timestamp offset mismatch");
_Static_assert(offsetof(sensors_event_t, data) == 0x18, "data offset mismatch");
_Static_assert(sizeof(hf_manager_cmd_t) == 52, "hf_manager_cmd_t size mismatch");
_Static_assert(sizeof(hf_manager_event_t) == 76, "hf_manager_event_t size mismatch");

/* ---- Configuration ---- */

typedef struct {
    int near_delta;
    int far_delta;
    int near_debounce;
    int far_debounce;
    int release_drop_min;
    int release_drop_pct;
    int plateau_tol;
    int plateau_samples;
    int far_up_tol;
    int far_up_samples;
} prox_config_t;

static const prox_config_t g_cfg = {
    .near_delta = 500,
    .far_delta = 240,
    .near_debounce = 2,
    .far_debounce = 2,
    .release_drop_min = 320,
    .release_drop_pct = 45,
    .plateau_tol = 80,
    .plateau_samples = 5,
    .far_up_tol = 40,
    .far_up_samples = 16,
};

static int64_t clock_boottime_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void load_config(prox_config_t* cfg) {
    *cfg = g_cfg;
    FILE* f = fopen(CONF_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char key[64];
        int val = 0;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, " %63[^= \t] = %d", key, &val) == 2) {
            if (strcmp(key, "near_delta") == 0 && val > 50) cfg->near_delta = val;
            else if (strcmp(key, "far_delta") == 0 && val >= 0) cfg->far_delta = val;
            else if (strcmp(key, "near_debounce") == 0 && val >= 1) cfg->near_debounce = val;
            else if (strcmp(key, "far_debounce") == 0 && val >= 1) cfg->far_debounce = val;
            else if (strcmp(key, "release_drop_min") == 0 && val > 50) cfg->release_drop_min = val;
            else if (strcmp(key, "release_drop_pct") == 0 && val > 0 && val <= 95) cfg->release_drop_pct = val;
            else if (strcmp(key, "plateau_tol") == 0 && val > 0) cfg->plateau_tol = val;
            else if (strcmp(key, "plateau_samples") == 0 && val >= 1) cfg->plateau_samples = val;
            else if (strcmp(key, "far_up_tol") == 0 && val > 0) cfg->far_up_tol = val;
            else if (strcmp(key, "far_up_samples") == 0 && val >= 1) cfg->far_up_samples = val;
        }
    }
    fclose(f);
    if (cfg->far_delta >= cfg->near_delta) {
        cfg->far_delta = (cfg->near_delta > 50) ? (cfg->near_delta - 50) : 0;
    }
}

static void maybe_reload_config(prox_config_t* cfg, int* had_conf,
                                struct timespec* last_mtime,
                                int64_t now_ns, int64_t* last_check_ns) {
    if (now_ns - *last_check_ns < 500000000LL) return;
    *last_check_ns = now_ns;

    struct stat st;
    if (stat(CONF_PATH, &st) == 0) {
        if (!*had_conf ||
            st.st_mtim.tv_sec != last_mtime->tv_sec ||
            st.st_mtim.tv_nsec != last_mtime->tv_nsec) {
            *had_conf = 1;
            *last_mtime = st.st_mtim;
            load_config(cfg);
            ALOGI("Config reloaded (near_delta=%d far_delta=%d drop_min=%d drop_pct=%d)",
                  cfg->near_delta, cfg->far_delta,
                  cfg->release_drop_min, cfg->release_drop_pct);
        }
    } else if (*had_conf) {
        *had_conf = 0;
        last_mtime->tv_sec = 0;
        last_mtime->tv_nsec = 0;
        *cfg = g_cfg;
        ALOGI("Config removed, restored defaults (near_delta=%d far_delta=%d)",
              cfg->near_delta, cfg->far_delta);
    }
}

static void write_live_status(int active, int is_near, int raw, int baseline,
                              int peak, const prox_config_t* cfg, int64_t now_ns) {
    FILE* f = fopen(LIVE_STATUS_TMP, "w");
    if (!f) return;
    long long ts_ms = (long long)(now_ns / 1000000LL);
    if (active) {
        fprintf(f,
                "active=1\n"
                "state=%s\n"
                "raw=%d\n"
                "baseline=%d\n"
                "peak=%d\n"
                "near_thresh=%d\n"
                "far_thresh=%d\n"
                "near_delta=%d\n"
                "far_delta=%d\n"
                "release_drop_min=%d\n"
                "release_drop_pct=%d\n"
                "ts_ms=%lld\n",
                is_near ? "NEAR" : "FAR",
                raw,
                baseline,
                peak,
                baseline + cfg->near_delta,
                baseline + cfg->far_delta,
                cfg->near_delta,
                cfg->far_delta,
                cfg->release_drop_min,
                cfg->release_drop_pct,
                ts_ms);
    } else {
        fprintf(f, "active=0\nts_ms=%lld\n", ts_ms);
    }
    fclose(f);
    chmod(LIVE_STATUS_TMP, 0644);
    rename(LIVE_STATUS_TMP, LIVE_STATUS_PATH);
}

/* ---- Global state ---- */

static pthread_mutex_t g_init_lock = PTHREAD_MUTEX_INITIALIZER;
static void* g_real_dso = NULL;
static sensors_module_t* g_real_mod = NULL;
static sensors_poll_device_1_t* g_real_dev = NULL;
static sensors_poll_device_1_t g_proxy_dev;

/* Event ring buffer */
#define RING_CAP 256
static pthread_mutex_t g_ring_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_ring_cond = PTHREAD_COND_INITIALIZER;
static sensors_event_t g_ring[RING_CAP];
static int g_ring_head = 0;
static int g_ring_tail = 0;
static int g_ring_count = 0;
static atomic_int g_closing = 0;

/* Reader thread */
static pthread_t g_reader_thread;
static int g_reader_started = 0;

/* Proximity monitor thread */
static pthread_mutex_t g_prox_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_prox_thread;
static int g_prox_started = 0;
static atomic_int g_prox_running = 0;

/* Wakelock helper via libpower.so */
typedef int (*acquire_wl_fn)(int lock, const char* id);
typedef int (*release_wl_fn)(const char* id);
static void* g_power_dso = NULL;
static acquire_wl_fn g_acquire_wl = NULL;
static release_wl_fn g_release_wl = NULL;

static void init_wakelock(void) {
    if (g_power_dso) return;
    g_power_dso = dlopen("libpower.so", RTLD_LAZY);
    if (!g_power_dso) {
        ALOGW("dlopen(libpower.so) failed: %s", dlerror());
        return;
    }
    g_acquire_wl = (acquire_wl_fn)dlsym(g_power_dso, "acquire_wake_lock");
    g_release_wl = (release_wl_fn)dlsym(g_power_dso, "release_wake_lock");
}

static void prox_acquire_wakelock(void) {
    init_wakelock();
    if (g_acquire_wl) {
        int rc = g_acquire_wl(1 /* PARTIAL_WAKE_LOCK */, WAKELOCK_NAME);
        if (rc < 0) ALOGW("acquire_wake_lock(%s) rc=%d", WAKELOCK_NAME, rc);
    }
}

static void prox_release_wakelock(void) {
    if (g_release_wl) {
        int rc = g_release_wl(WAKELOCK_NAME);
        if (rc < 0 && rc != -ENOENT) ALOGW("release_wake_lock(%s) rc=%d", WAKELOCK_NAME, rc);
    }
}

static int ensure_real_module(void) {
    pthread_mutex_lock(&g_init_lock);
    if (g_real_mod) {
        pthread_mutex_unlock(&g_init_lock);
        return 0;
    }
    g_real_dso = dlopen(REAL_HAL_PATH, RTLD_NOW);
    if (!g_real_dso) {
        ALOGE("dlopen(%s) failed: %s", REAL_HAL_PATH, dlerror());
        pthread_mutex_unlock(&g_init_lock);
        return -ELIBACC;
    }
    g_real_mod = (sensors_module_t*)dlsym(g_real_dso, "HMI");
    if (!g_real_mod) {
        ALOGE("dlsym(HMI) failed: %s", dlerror());
        dlclose(g_real_dso);
        g_real_dso = NULL;
        pthread_mutex_unlock(&g_init_lock);
        return -EINVAL;
    }
    ALOGI("Loaded real HAL %s (id=%s, name=%s)", REAL_HAL_PATH,
          g_real_mod->common.id ? g_real_mod->common.id : "?",
          g_real_mod->common.name ? g_real_mod->common.name : "?");
    pthread_mutex_unlock(&g_init_lock);
    return 0;
}

static void ring_push(const sensors_event_t* ev) {
    pthread_mutex_lock(&g_ring_lock);
    if (g_ring_count == RING_CAP) {
        /* Drop oldest head if ring buffer is full */
        g_ring_head = (g_ring_head + 1) % RING_CAP;
        g_ring_count--;
    }
    g_ring[g_ring_tail] = *ev;
    g_ring_tail = (g_ring_tail + 1) % RING_CAP;
    g_ring_count++;
    pthread_cond_signal(&g_ring_cond);
    pthread_mutex_unlock(&g_ring_lock);
}

static void emit_prox_event(int is_near) {
    sensors_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.version = (int32_t)sizeof(sensors_event_t);
    ev.sensor = PROX_HANDLE;
    ev.type = PROX_TYPE;
    ev.timestamp = clock_boottime_ns();
    ev.data[0] = is_near ? 0.0f : 5.0f;
    ring_push(&ev);
}

static int hf_write_cmd(int fd, const hf_manager_cmd_t* cmd) {
    ssize_t rc;
    do {
        rc = write(fd, cmd, sizeof(*cmd));
    } while (rc < 0 && errno == EINTR);
    /* MTK hf_manager_write returns 0 on success, < 0 on error */
    return (rc < 0) ? -errno : 0;
}

static int hf_set_raw(int fd, int enable) {
    hf_manager_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.sensor_type = PROX_HANDLE;
    cmd.action = 6; /* HF_MANAGER_REQUEST_BIAS / RAW_DATA */
    cmd.length = 1;
    cmd.data[0] = enable ? 1 : 0;
    return hf_write_cmd(fd, &cmd);
}

static int hf_set_enable(int fd, int enable, int64_t delay_ns) {
    hf_manager_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.sensor_type = PROX_HANDLE;
    cmd.action = enable ? 1 : 0;
    if (enable) {
        cmd.length = 16;
        int64_t latency = 0;
        memcpy(&cmd.data[0], &delay_ns, sizeof(delay_ns));
        memcpy(&cmd.data[8], &latency, sizeof(latency));
    }
    return hf_write_cmd(fd, &cmd);
}

static void* prox_monitor_loop(void* arg) {
    (void)arg;
    prox_config_t cfg;
    load_config(&cfg);

    int had_conf = 0;
    struct timespec last_mtime = {0, 0};
    struct stat st;
    if (stat(CONF_PATH, &st) == 0) {
        had_conf = 1;
        last_mtime = st.st_mtim;
    }
    int64_t last_conf_check_ns = clock_boottime_ns();
    int64_t last_status_write_ns = 0;

    prox_acquire_wakelock();

    int fd = open(HF_DEV_PATH, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        ALOGE("open(%s) failed: %s", HF_DEV_PATH, strerror(errno));
        prox_release_wakelock();
        return NULL;
    }

    int rc_raw = hf_set_raw(fd, 1);
    int rc_en = hf_set_enable(fd, 1, 50000000LL /* 20 Hz */);
    if (rc_raw < 0 || rc_en < 0) {
        ALOGE("hf_manager enable failed: raw=%d en=%d", rc_raw, rc_en);
        close(fd);
        prox_release_wakelock();
        return NULL;
    }

    ALOGI("Monitor started (near_delta=%d far_delta=%d drop_min=%d drop_pct=%d)",
          cfg.near_delta, cfg.far_delta, cfg.release_drop_min, cfg.release_drop_pct);

    int initialized = 0;
    int is_near = 0;
    int baseline = 0;
    int peak = 0;
    int last_raw = 0;
    int near_cnt = 0;
    int far_cnt = 0;
    int plateau_anchor = 0;
    int plateau_cnt = 0;
    int far_up_anchor = 0;
    int far_up_cnt = 0;

    hf_manager_event_t evs[16];
    struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };

    while (atomic_load(&g_prox_running)) {
        pfd.revents = 0;
        int prc = poll(&pfd, 1, 200);
        int64_t now_ns = clock_boottime_ns();
        maybe_reload_config(&cfg, &had_conf, &last_mtime, now_ns, &last_conf_check_ns);
        if (prc < 0) {
            if (errno == EINTR) continue;
            ALOGE("poll(%s) error: %s", HF_DEV_PATH, strerror(errno));
            break;
        }
        if (prc == 0 || !(pfd.revents & POLLIN)) {
            if (initialized && (now_ns - last_status_write_ns >= 500000000LL)) {
                write_live_status(1, is_near, last_raw, baseline, peak, &cfg, now_ns);
                last_status_write_ns = now_ns;
            }
            continue;
        }

        ssize_t nbytes = read(fd, evs, sizeof(evs));
        if (nbytes < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            ALOGE("read(%s) error: %s", HF_DEV_PATH, strerror(errno));
            break;
        }
        int nev = (int)(nbytes / (ssize_t)sizeof(hf_manager_event_t));
        for (int i = 0; i < nev; i++) {
            if (evs[i].sensor_type != PROX_HANDLE || evs[i].action != 6) continue;
            int raw = evs[i].word[0];
            if (raw <= 0 || raw > 65535) continue;
            last_raw = raw;
            now_ns = clock_boottime_ns();

            int state_changed = 0;
            if (!initialized) {
                initialized = 1;
                is_near = 0;
                baseline = raw;
                far_up_anchor = raw;
                far_up_cnt = 0;
                emit_prox_event(0);
                ALOGI("state=FAR (init) raw=%d baseline=%d peak=0", raw, baseline);
                state_changed = 1;
            } else if (!is_near) {
                if (raw < baseline) {
                    baseline = raw;
                    far_up_anchor = raw;
                    far_up_cnt = 0;
                } else if (abs(raw - far_up_anchor) <= cfg.far_up_tol &&
                           raw < baseline + cfg.near_delta) {
                    far_up_cnt++;
                    if (far_up_cnt >= cfg.far_up_samples) {
                        baseline = raw;
                        far_up_cnt = 0;
                    }
                } else {
                    far_up_anchor = raw;
                    far_up_cnt = 1;
                }

                if (raw >= baseline + cfg.near_delta) {
                    near_cnt++;
                    if (near_cnt >= cfg.near_debounce) {
                        is_near = 1;
                        peak = raw;
                        near_cnt = 0;
                        far_cnt = 0;
                        plateau_anchor = raw;
                        plateau_cnt = 0;
                        emit_prox_event(1);
                        ALOGI("state=NEAR (trigger) raw=%d baseline=%d peak=%d",
                              raw, baseline, peak);
                        state_changed = 1;
                    }
                } else {
                    near_cnt = 0;
                }
            } else {
                if (raw > peak) peak = raw;

                if (raw <= baseline + cfg.far_delta) {
                    far_cnt++;
                    if (far_cnt >= cfg.far_debounce) {
                        is_near = 0;
                        far_cnt = 0;
                        near_cnt = 0;
                        plateau_cnt = 0;
                        if (raw < baseline) baseline = raw;
                        far_up_anchor = raw;
                        far_up_cnt = 0;
                        emit_prox_event(0);
                        ALOGI("state=FAR (normal) raw=%d baseline=%d peak=%d",
                              raw, baseline, peak);
                        state_changed = 1;
                    }
                } else {
                    far_cnt = 0;
                }

                if (!state_changed) {
                    int drop_req = (peak - baseline) * cfg.release_drop_pct / 100;
                    if (drop_req < cfg.release_drop_min) drop_req = cfg.release_drop_min;

                    if (raw <= peak - drop_req) {
                        if (abs(raw - plateau_anchor) <= cfg.plateau_tol) {
                            plateau_cnt++;
                        } else {
                            plateau_anchor = raw;
                            plateau_cnt = 1;
                        }
                        if (plateau_cnt >= cfg.plateau_samples) {
                            int prev_base = baseline;
                            is_near = 0;
                            baseline = raw;
                            far_cnt = 0;
                            near_cnt = 0;
                            plateau_cnt = 0;
                            far_up_anchor = raw;
                            far_up_cnt = 0;
                            emit_prox_event(0);
                            ALOGI("state=FAR (anti-stuck) raw=%d baseline=%d (was %d) peak=%d",
                                  raw, baseline, prev_base, peak);
                            state_changed = 1;
                        }
                    } else {
                        plateau_anchor = raw;
                        plateau_cnt = 0;
                    }
                }
            }

            if (state_changed || (now_ns - last_status_write_ns >= 150000000LL)) {
                write_live_status(1, is_near, raw, baseline, peak, &cfg, now_ns);
                last_status_write_ns = now_ns;
            }
        }
    }

    write_live_status(0, 0, 0, 0, 0, &cfg, clock_boottime_ns());
    hf_set_raw(fd, 0);
    hf_set_enable(fd, 0, 0);
    close(fd);
    prox_release_wakelock();
    ALOGI("Monitor stopped");
    return NULL;
}

static void start_prox_monitor(void) {
    pthread_mutex_lock(&g_prox_lock);
    if (!g_prox_started) {
        atomic_store(&g_prox_running, 1);
        if (pthread_create(&g_prox_thread, NULL, prox_monitor_loop, NULL) == 0) {
            g_prox_started = 1;
        } else {
            atomic_store(&g_prox_running, 0);
            ALOGE("Failed to spawn prox_monitor_loop");
        }
    }
    pthread_mutex_unlock(&g_prox_lock);
}

static void stop_prox_monitor(void) {
    pthread_mutex_lock(&g_prox_lock);
    if (g_prox_started) {
        atomic_store(&g_prox_running, 0);
        pthread_join(g_prox_thread, NULL);
        g_prox_started = 0;
    }
    pthread_mutex_unlock(&g_prox_lock);
}

static void* real_reader_loop(void* arg) {
    (void)arg;
    sensors_event_t buf[64];
    while (!atomic_load(&g_closing)) {
        int n = g_real_dev->poll(g_real_dev, buf, 64);
        if (n < 0) {
            if (errno == EINTR) continue;
            ALOGW("real_dev->poll returned %d (errno=%d)", n, errno);
            usleep(10000);
            continue;
        }
        for (int i = 0; i < n; i++) {
            /* Filter ONLY SCP proximity data events; pass META_DATA (flush) & all other sensors */
            if (buf[i].sensor == PROX_HANDLE && buf[i].type == PROX_TYPE) {
                continue;
            }
            ring_push(&buf[i]);
        }
    }
    return NULL;
}

/* ---- Proxy device methods ---- */

static int proxy_activate(struct sensors_poll_device_1* dev, int sensor_handle, int enabled) {
    (void)dev;
    if (sensor_handle == PROX_HANDLE) {
        if (enabled) {
            int rc = g_real_dev->activate(g_real_dev, sensor_handle, enabled);
            start_prox_monitor();
            return rc;
        } else {
            stop_prox_monitor();
            return g_real_dev->activate(g_real_dev, sensor_handle, enabled);
        }
    }
    return g_real_dev->activate(g_real_dev, sensor_handle, enabled);
}

static int proxy_setDelay(struct sensors_poll_device_1* dev, int sensor_handle, int64_t ns) {
    (void)dev;
    return g_real_dev->setDelay(g_real_dev, sensor_handle, ns);
}

static int proxy_poll(struct sensors_poll_device_1* dev, sensors_event_t* data, int count) {
    (void)dev;
    if (count <= 0) return -EINVAL;
    pthread_mutex_lock(&g_ring_lock);
    while (g_ring_count == 0 && !atomic_load(&g_closing)) {
        pthread_cond_wait(&g_ring_cond, &g_ring_lock);
    }
    int n = 0;
    while (n < count && g_ring_count > 0) {
        data[n++] = g_ring[g_ring_head];
        g_ring_head = (g_ring_head + 1) % RING_CAP;
        g_ring_count--;
    }
    pthread_mutex_unlock(&g_ring_lock);
    return n;
}

static int proxy_batch(struct sensors_poll_device_1* dev, int sensor_handle, int flags,
                       int64_t sampling_period_ns, int64_t max_report_latency_ns) {
    (void)dev;
    return g_real_dev->batch(g_real_dev, sensor_handle, flags, sampling_period_ns, max_report_latency_ns);
}

static int proxy_flush(struct sensors_poll_device_1* dev, int sensor_handle) {
    (void)dev;
    return g_real_dev->flush(g_real_dev, sensor_handle);
}

static int proxy_inject_sensor_data(struct sensors_poll_device_1* dev, const sensors_event_t* data) {
    (void)dev;
    if (g_real_dev->inject_sensor_data) {
        return g_real_dev->inject_sensor_data(g_real_dev, data);
    }
    return 0;
}

static int proxy_register_direct_channel(struct sensors_poll_device_1* dev, const void* mem, int channel_handle) {
    (void)dev;
    if (g_real_dev->register_direct_channel) {
        return g_real_dev->register_direct_channel(g_real_dev, mem, channel_handle);
    }
    return -ENOSYS;
}

static int proxy_config_direct_report(struct sensors_poll_device_1* dev, int sensor_handle,
                                      int channel_handle, const void* config) {
    (void)dev;
    if (g_real_dev->config_direct_report) {
        return g_real_dev->config_direct_report(g_real_dev, sensor_handle, channel_handle, config);
    }
    return -ENOSYS;
}

static int proxy_close(struct hw_device_t* dev) {
    (void)dev;
    stop_prox_monitor();
    atomic_store(&g_closing, 1);
    pthread_mutex_lock(&g_ring_lock);
    pthread_cond_broadcast(&g_ring_cond);
    pthread_mutex_unlock(&g_ring_lock);
    if (g_reader_started) {
        pthread_detach(g_reader_thread);
        g_reader_started = 0;
    }
    if (g_real_dev && g_real_dev->common.close) {
        return g_real_dev->common.close(&g_real_dev->common);
    }
    return 0;
}

/* ---- Module methods ---- */

static int proxy_get_sensors_list(struct sensors_module_t* module, const void** list) {
    (void)module;
    int rc = ensure_real_module();
    if (rc != 0) return rc;
    return g_real_mod->get_sensors_list(g_real_mod, list);
}

static int proxy_set_operation_mode(unsigned int mode) {
    int rc = ensure_real_module();
    if (rc != 0) return rc;
    if (g_real_mod->set_operation_mode) {
        return g_real_mod->set_operation_mode(mode);
    }
    return -EINVAL;
}

static int proxy_open(const struct hw_module_t* module, const char* id,
                      struct hw_device_t** device) {
    int rc = ensure_real_module();
    if (rc != 0) return rc;

    struct hw_device_t* real_hw = NULL;
    rc = g_real_mod->common.methods->open(&g_real_mod->common, id, &real_hw);
    if (rc != 0 || !real_hw) {
        ALOGE("real_mod->open failed: rc=%d", rc);
        return rc;
    }
    g_real_dev = (sensors_poll_device_1_t*)real_hw;

    memset(&g_proxy_dev, 0, sizeof(g_proxy_dev));
    g_proxy_dev.common.tag = HARDWARE_DEVICE_TAG;
    g_proxy_dev.common.version = g_real_dev->common.version;
    g_proxy_dev.common.module = (struct hw_module_t*)module;
    g_proxy_dev.common.close = proxy_close;
    g_proxy_dev.activate = proxy_activate;
    g_proxy_dev.setDelay = proxy_setDelay;
    g_proxy_dev.poll = proxy_poll;
    g_proxy_dev.batch = proxy_batch;
    g_proxy_dev.flush = proxy_flush;
    g_proxy_dev.inject_sensor_data = proxy_inject_sensor_data;
    g_proxy_dev.register_direct_channel = proxy_register_direct_channel;
    g_proxy_dev.config_direct_report = proxy_config_direct_report;

    atomic_store(&g_closing, 0);
    if (!g_reader_started) {
        if (pthread_create(&g_reader_thread, NULL, real_reader_loop, NULL) == 0) {
            g_reader_started = 1;
        } else {
            ALOGE("Failed to spawn real_reader_loop");
        }
    }

    *device = &g_proxy_dev.common;
    ALOGI("Opened proxy sensor HAL device (version=0x%08x)", g_proxy_dev.common.version);
    return 0;
}

static struct hw_module_methods_t g_proxy_methods = {
    .open = proxy_open,
};

__attribute__((visibility("default")))
struct sensors_module_t HMI = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = 1,
        .hal_api_version = 0,
        .id = "sensors",
        .name = "Q25 Proximity Fix Sensor Proxy v1.1",
        .author = "nozerorma",
        .methods = &g_proxy_methods,
    },
    .get_sensors_list = proxy_get_sensors_list,
    .set_operation_mode = proxy_set_operation_mode,
};
