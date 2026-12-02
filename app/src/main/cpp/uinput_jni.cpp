// Virtual Xbox Wireless Controller via Linux /dev/uhid (BUS_BLUETOOTH, 0x045E:0x02FD).
// Sidecar mouse/keyboard remain on /dev/uinput (non-fatal if unavailable).
// Must run with a UID that has SELinux permission to open /dev/uhid
// (typically shell via Shizuku, or root). Plain app UID will be denied.

#include <jni.h>
#include <android/log.h>
#include <linux/uinput.h>
#include <linux/uhid.h>
#include <linux/input.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <string>
#include <algorithm>
#include <poll.h>

#define LOG_TAG "uinput_jni"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// Official Microsoft Xbox Wireless Controller (Model 1708, 0x045E:0x02FD, fw 0x0903)
// Bluetooth HID Report Descriptor — verified against Linux hid-input and Android's
// /system/usr/keylayout/Vendor_045e_Product_02fd.kl:
//   Input Report ID 0x01 (21 bytes total):
//     [0]     Report ID (0x01)
//     [1..2]  Left Stick X  (ABS_X,  uint16 LE, 0..65535, center 32768; + = right)
//     [3..4]  Left Stick Y  (ABS_Y,  uint16 LE, 0..65535, center 32768; - = up, + = down)
//     [5..6]  Right Stick X (ABS_Z,  uint16 LE, 0..65535, center 32768)
//     [7..8]  Right Stick Y (ABS_RZ, uint16 LE, 0..65535, center 32768)
//     [9..10] Right Stick X duplicated (ABS_RX usage Rx 0x33, same data as [5..6])
//     [11..12]Right Stick Y duplicated (ABS_RY usage Ry 0x34, same data as [7..8])
//     [13..14]Left Trigger  (ABS_BRAKE, 10-bit uint16 LE, 0..1023)
//     [15..16]Right Trigger (ABS_GAS,   10-bit uint16 LE, 0..1023)
//     [17]    D-Pad Hat Switch (ABS_HAT0X/Y, 4-bit 1..8 clockwise from N, 0=neutral)
//     [18..19]Buttons 1..15 (A=0, B=1, X=3, Y=4, LB=6, RB=7, Start=11, Mode=12, LS=13, RS=14)
//     [20]    Consumer AC Back (bit 0 = View/Select -> KEY_BACK 158 -> BUTTON_SELECT)
//   Output Report ID 0x03 (9 bytes total): Rumble actuator feedback
//
//   Axes are unsigned 0..65535 centered at 32768 for the sticks (the 12.5% flat the
//   02fd.kl applies then matches real hardware; signed axes double it to 25% and make
//   the sticks feel dead/erratic). The extra Rx/Ry (0x33/0x34) usages duplicate the
//   right stick so Android also peers ABS_RX/ABS_RY — games (e.g. Call of Duty: Mobile)
//   probe for a right stick via AXIS_RX/AXIS_RY; without them they fall back to an
//   absolute camera-position mapping (the stick "snaps back to center" on release).
static const uint8_t XBOX_WIRELESS_HID_DESCRIPTOR[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop Ctrls)
    0x09, 0x05,        // Usage (Game Pad)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x01,        //   Report ID (1)

    // Left Stick: X (0x30), Y (0x31) — 16-bit unsigned 0..65535
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x15, 0x00,        //     Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00, // Logical Maximum (65535)
    0x95, 0x02,        //     Report Count (2)
    0x75, 0x10,        //     Report Size (16)
    0x81, 0x02,        //     Input (Data,Var,Abs)
    0xC0,              //   End Collection

    // Right Stick: Z (0x32), Rz (0x35) + Rx (0x33), Ry (0x34) duplicates —
    // 16-bit unsigned 0..65535. Rx/Ry carry the same data as Z/Rz.
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x09, 0x32,        //     Usage (Z)      -> ABS_Z      (right stick X)
    0x09, 0x35,        //     Usage (Rz)     -> ABS_RZ     (right stick Y)
    0x09, 0x33,        //     Usage (Rx)     -> ABS_RX     (right stick X, duplicate)
    0x09, 0x34,        //     Usage (Ry)     -> ABS_RY     (right stick Y, duplicate)
    0x15, 0x00,        //     Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00, // Logical Maximum (65535)
    0x95, 0x04,        //     Report Count (4)
    0x75, 0x10,        //     Report Size (16)
    0x81, 0x02,        //     Input (Data,Var,Abs)
    0xC0,              //   End Collection

    // Left Trigger: Sim Ctrls -> Brake (ABS_BRAKE -> LTRIGGER), 10-bit 0..1023 + 6-bit pad
    0x05, 0x02,        //   Usage Page (Sim Ctrls)
    0x09, 0xC5,        //   Usage (Brake)
    0x15, 0x00,        //   Logical Minimum (0)
    0x26, 0xFF, 0x03,  //   Logical Maximum (1023)
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x0A,        //   Report Size (10)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x00,        //   Logical Maximum (0)
    0x75, 0x06,        //   Report Size (6)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x03,        //   Input (Const,Var,Abs)

    // Right Trigger: Sim Ctrls -> Accelerator (ABS_GAS -> RTRIGGER), 10-bit 0..1023 + 6-bit pad
    0x05, 0x02,        //   Usage Page (Sim Ctrls)
    0x09, 0xC4,        //   Usage (Accelerator)
    0x15, 0x00,        //   Logical Minimum (0)
    0x26, 0xFF, 0x03,  //   Logical Maximum (1023)
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x0A,        //   Report Size (10)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x00,        //   Logical Maximum (0)
    0x75, 0x06,        //   Report Size (6)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x03,        //   Input (Const,Var,Abs)

    // D-Pad Hat Switch (1..8 clockwise from North, 0 = neutral/null) + 4-bit pad
    0x05, 0x01,        //   Usage Page (Generic Desktop Ctrls)
    0x09, 0x39,        //   Usage (Hat switch)
    0x15, 0x01,        //   Logical Minimum (1)
    0x25, 0x08,        //   Logical Maximum (8)
    0x35, 0x00,        //   Physical Minimum (0)
    0x46, 0x3B, 0x01,  //   Physical Maximum (315)
    0x66, 0x14, 0x00,  //   Unit (English Rotation)
    0x75, 0x04,        //   Report Size (4)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x42,        //   Input (Data,Var,Abs,Null)
    0x75, 0x04,        //   Report Size (4)
    0x95, 0x01,        //   Report Count (1)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x00,        //   Logical Maximum (0)
    0x35, 0x00,        //   Physical Minimum (0)
    0x45, 0x00,        //   Physical Maximum (0)
    0x65, 0x00,        //   Unit (None)
    0x81, 0x03,        //   Input (Const,Var,Abs)

    // Buttons 1..15 (15 bits + 1-bit pad)
    0x05, 0x09,        //   Usage Page (Button)
    0x19, 0x01,        //   Usage Minimum (0x01)
    0x29, 0x0F,        //   Usage Maximum (0x0F)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x0F,        //   Report Count (15)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x00,        //   Logical Maximum (0)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x03,        //   Input (Const,Var,Abs)

    // Consumer Page: AC Back (KEY_BACK 158 -> BUTTON_SELECT / View) + 7-bit pad
    0x05, 0x0C,        //   Usage Page (Consumer)
    0x0A, 0x24, 0x02,  //   Usage (AC Back)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x01,        //   Report Size (1)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x00,        //   Logical Maximum (0)
    0x75, 0x07,        //   Report Size (7)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x03,        //   Input (Const,Var,Abs)

    // Output Report ID 3: Rumble / Force Feedback (8 bytes payload)
    0x05, 0x0F,        //   Usage Page (PID Page)
    0x09, 0x21,        //   Usage (Set Effect Report)
    0x85, 0x03,        //   Report ID (3)
    0xA1, 0x02,        //   Collection (Logical)
    0x09, 0x97,        //     Usage (DC Enable Actuators)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x75, 0x04,        //     Report Size (4)
    0x95, 0x01,        //     Report Count (1)
    0x91, 0x02,        //     Output (Data,Var,Abs)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x00,        //     Logical Maximum (0)
    0x75, 0x04,        //     Report Size (4)
    0x95, 0x01,        //     Report Count (1)
    0x91, 0x03,        //     Output (Const,Var,Abs)
    0x09, 0x70,        //     Usage (Magnitude)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x64,        //     Logical Maximum (100)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x04,        //     Report Count (4)
    0x91, 0x02,        //     Output (Data,Var,Abs)
    0x09, 0x50,        //     Usage (Duration)
    0x66, 0x01, 0x10,  //     Unit (SI Linear, Seconds)
    0x55, 0x0E,        //     Unit Exponent (-2)
    0x15, 0x00,        //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  //     Logical Maximum (255)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x91, 0x02,        //     Output (Data,Var,Abs)
    0x09, 0xA7,        //     Usage (Start Delay)
    0x15, 0x00,        //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  //     Logical Maximum (255)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x91, 0x02,        //     Output (Data,Var,Abs)
    0x65, 0x00,        //     Unit (None)
    0x55, 0x00,        //     Unit Exponent (0)
    0x09, 0x7C,        //     Usage (Loop Count)
    0x15, 0x00,        //     Logical Minimum (0)
    0x26, 0xFF, 0x00,  //     Logical Maximum (255)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x91, 0x02,        //     Output (Data,Var,Abs)
    0xC0,              //   End Collection
    0xC0               // End Collection
};

static constexpr uint16_t XBOX_UHID_BUS     = BUS_BLUETOOTH; // 0x05
static constexpr uint16_t XBOX_UHID_VENDOR  = 0x045E;        // Microsoft
static constexpr uint16_t XBOX_UHID_PRODUCT = 0x02FD;        // Xbox Wireless Controller (BT)
static constexpr uint32_t XBOX_UHID_VERSION = 0x0903;
static constexpr const char* XBOX_UHID_NAME = "Xbox Wireless Controller";
static constexpr uint16_t POWERA_VENDOR_ID  = 0x20D6;

// Gamepad profiles — all gamepad profiles now create a /dev/uhid Xbox Wireless Controller
// (BUS_BLUETOOTH, 0x045E:0x02FD) for native game compatibility (e.g. Call of Duty: Mobile).
struct gamepad_profile {
    int id;
    uint16_t vid;
    uint16_t pid;
    const char* name;
    bool mouse_mode;
};

static const gamepad_profile PROFILES[] = {
    { 0, XBOX_UHID_VENDOR, XBOX_UHID_PRODUCT, XBOX_UHID_NAME,          false }, // XBOX_360 -> UHID Xbox Wireless
    { 1, XBOX_UHID_VENDOR, XBOX_UHID_PRODUCT, XBOX_UHID_NAME,          false }, // XBOX_ONE -> UHID Xbox Wireless
    { 2, 0x054C,           0x05C4,            XBOX_UHID_NAME,          false }, // DS4      -> UHID Xbox Wireless
    { 3, 0x054C,           0x0CE6,            XBOX_UHID_NAME,          false }, // DualSense-> UHID Xbox Wireless
    { 4, 0x046D,           0xC077,            "Steam Controller Desktop", true }, // MOUSE
};

// Keyboard keys exposed in mouse mode. Order MUST match MouseKeyBit in MouseTarget.kt.
static const int MOUSE_KEYS[] = {
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,        // 0..3
    KEY_ENTER, KEY_BACK, KEY_TAB, KEY_SPACE,      // 4..7
    KEY_HOME, KEY_ESC,                            // 8..9
    KEY_VOLUMEUP, KEY_VOLUMEDOWN,                 // 10..11
    KEY_PLAYPAUSE, KEY_MENU,                      // 12..13
    KEY_BACKSPACE,                                // 14
    KEY_SELECT,                                   // 15 → AKEYCODE_DPAD_CENTER, required to "click" on Leanback IME keys
};
static constexpr int MOUSE_KEY_COUNT = sizeof(MOUSE_KEYS) / sizeof(MOUSE_KEYS[0]);
// Bits 16,17,18 = BTN_LEFT, BTN_RIGHT, BTN_MIDDLE (handled separately).

static const gamepad_profile* find_profile(int id) {
    for (const auto& p : PROFILES) if (p.id == id) return &p;
    return &PROFILES[0];  // fallback Xbox 360
}

// Axis ranges matching real Xbox 360 reports
#define STICK_MIN   -32768
#define STICK_MAX    32767
#define TRIG_MIN     0
#define TRIG_MAX     255
#define HAT_MIN     -1
#define HAT_MAX      1

// Up to three uinput devices live in parallel:
//   - g_fd_gamepad: emulated controller (Xbox/PS profiles), opened R/W for FF rumble.
//   - g_fd_mouse:   pure mouse (EV_REL + 3 mouse buttons). Always present alongside
//                   the gamepad as a "sidecar" so the right trackpad can drive a
//                   real cursor while games still see a gamepad. In Desktop mode
//                   this IS the primary device.
//   - g_fd_kbd:     pure keyboard (EV_KEY). Sidecar in gamepad mode (enables
//                   keyboard-key mappings on back paddles etc.); primary in Desktop.
// A single device declaring EV_REL+EV_KEY together gets classified SOURCE_MOUSE
// by Android, which makes IMEs ignore its key events — splitting into separate
// fds mirrors how a real composite USB keyboard+mouse combo looks.
static int g_fd_gamepad = -1; // /dev/uhid fd for the virtual Xbox Wireless Controller
static int g_fd_mouse   = -1;
static int g_fd_kbd     = -1;

static std::mutex g_uhid_write_mutex;
static std::atomic<bool> g_uhid_running{false};
static std::thread g_uhid_event_thread;

// Cached "last frame" state for delta encoding in sendMouseFrame.
// Reset on every destroy_devices() so a new device starts from a clean slate.
static int g_last_mouse_buttons = 0;
static int g_last_kbd_keys      = 0;

static int set_bit_or_log(int fd, unsigned long req, int bit, const char* what) {
    if (ioctl(fd, req, bit) < 0) {
        LOGE("ioctl %s bit=%d failed: %s", what, bit, strerror(errno));
        return -1;
    }
    return 0;
}

static int write_event(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type  = type;
    ev.code  = code;
    ev.value = value;
    if (write(fd, &ev, sizeof(ev)) != (ssize_t)sizeof(ev)) {
        LOGE("write event t=%d c=%d v=%d failed: %s", type, code, value, strerror(errno));
        return -1;
    }
    return 0;
}

static int uhid_write(int fd, const struct uhid_event* ev) {
    std::lock_guard<std::mutex> lock(g_uhid_write_mutex);
    ssize_t ret = write(fd, ev, sizeof(*ev));
    if (ret < 0) {
        LOGE("uhid write type=%u failed: %s", ev->type, strerror(errno));
        return -1;
    }
    if (ret != (ssize_t)sizeof(*ev)) {
        LOGE("uhid short write: %zd != %zu", ret, sizeof(*ev));
        return -1;
    }
    return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_canOpen(JNIEnv*, jclass) {
    int fd = open("/dev/uhid", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        LOGI("canOpen: /dev/uhid open denied: %s", strerror(errno));
        return JNI_FALSE;
    }
    close(fd);
    return JNI_TRUE;
}

// Latest rumble command pulled by Kotlin via pollFFEvent().
// strong/weak are 0..65535. -1 means "no pending event".
static std::atomic<int32_t> g_pending_strong{-1};
static std::atomic<int32_t> g_pending_weak{-1};

static void uhid_event_loop(int fd) {
    LOGI("uhid event loop started (fd=%d)", fd);
    while (g_uhid_running.load()) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int res = poll(&pfd, 1, 50);
        if (res <= 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            LOGE("uhid poll error/hup revents=0x%x", pfd.revents);
            break;
        }
        if (!(pfd.revents & POLLIN)) continue;

        struct uhid_event ev;
        memset(&ev, 0, sizeof(ev));
        ssize_t rd = read(fd, &ev, sizeof(ev));
        if (rd <= 0) {
            if (rd < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            break;
        }

        switch (ev.type) {
            case UHID_START:
                LOGI("UHID_START (dev_flags=0x%llx)", (unsigned long long)ev.u.start.dev_flags);
                break;
            case UHID_STOP:
                LOGI("UHID_STOP");
                break;
            case UHID_OPEN:
                LOGI("UHID_OPEN");
                break;
            case UHID_CLOSE:
                LOGI("UHID_CLOSE");
                break;
            case UHID_OUTPUT: {
                const uint8_t* data = ev.u.output.data;
                const uint16_t size = ev.u.output.size;
                // Xbox Wireless rumble output report (Report ID 0x03):
                // [0]=0x03, [1]=actuators mask (bit1=left/strong, bit0=right/weak),
                // [2]=left trigger, [3]=right trigger, [4]=strong (0..100), [5]=weak (0..100)
                if (size >= 6 && data[0] == 0x03) {
                    const uint8_t enable = data[1];
                    const int32_t strong = (enable & 0x02) ? ((int32_t)data[4] * 65535 / 100) : 0;
                    const int32_t weak   = (enable & 0x01) ? ((int32_t)data[5] * 65535 / 100) : 0;
                    g_pending_strong.store(std::clamp(strong, 0, 65535));
                    g_pending_weak.store(std::clamp(weak, 0, 65535));
                }
                break;
            }
            case UHID_GET_REPORT: {
                struct uhid_event reply;
                memset(&reply, 0, sizeof(reply));
                reply.type = UHID_GET_REPORT_REPLY;
                reply.u.get_report_reply.id = ev.u.get_report.id;
                reply.u.get_report_reply.err = 0;
                reply.u.get_report_reply.size = 1;
                reply.u.get_report_reply.data[0] = ev.u.get_report.rnum;
                uhid_write(fd, &reply);
                break;
            }
            case UHID_SET_REPORT: {
                struct uhid_event reply;
                memset(&reply, 0, sizeof(reply));
                reply.type = UHID_SET_REPORT_REPLY;
                reply.u.set_report_reply.id = ev.u.set_report.id;
                reply.u.set_report_reply.err = 0;
                uhid_write(fd, &reply);
                break;
            }
            default:
                break;
        }
    }
    LOGI("uhid event loop stopped");
}

// Helper: finalise a uinput device with the given identity strings and create it.
static int finalize_device(int fd, uint16_t vid, uint16_t pid, const char* name, uint32_t ff_effects_max) {
    struct uinput_setup us;
    memset(&us, 0, sizeof(us));
    us.id.bustype = BUS_USB;
    us.id.vendor  = vid;
    us.id.product = pid;
    us.id.version = 0x0114;
    us.ff_effects_max = ff_effects_max;
    strncpy(us.name, name, UINPUT_MAX_NAME_SIZE - 1);
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0) {
        LOGE("UI_DEV_SETUP failed: %s", strerror(errno));
        return -1;
    }
    if (ioctl(fd, UI_DEV_CREATE) < 0) {
        LOGE("UI_DEV_CREATE failed: %s", strerror(errno));
        return -1;
    }
    return 0;
}

// Set up a pure mouse device (EV_REL + 3 mouse buttons). Returns fd or -1.
static int create_mouse_fd(uint16_t vid, uint16_t pid) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { LOGE("open /dev/uinput (mouse) failed: %s", strerror(errno)); return -1; }
    if (set_bit_or_log(fd, UI_SET_EVBIT,  EV_KEY,    "mouse EV_KEY")    < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_EVBIT,  EV_REL,    "mouse EV_REL")    < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_EVBIT,  EV_SYN,    "mouse EV_SYN")    < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_RELBIT, REL_X,     "REL_X")           < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_RELBIT, REL_Y,     "REL_Y")           < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_RELBIT, REL_WHEEL, "REL_WHEEL")       < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_KEYBIT, BTN_LEFT,   "BTN_LEFT")       < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_KEYBIT, BTN_RIGHT,  "BTN_RIGHT")      < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_KEYBIT, BTN_MIDDLE, "BTN_MIDDLE")     < 0) goto fail;
    if (finalize_device(fd, vid, pid, "Steam Controller Mouse", 0) < 0) goto fail;
    return fd;
fail:
    close(fd);
    return -1;
}

// Set up a pure keyboard device (EV_KEY only). Returns fd or -1.
//
// `full_alpha` declares the full A-Z/0-9 alphabet so Android's EventHub classifies
// this device as INPUT_DEVICE_CLASS_ALPHAKEY + DPAD (needed on Android TV so the
// Leanback IME routes DPAD navigation correctly — see comment below). ONLY pass
// true for the Desktop-mode keyboard. Passing true for the gamepad-mode sidecar
// makes Android believe a real hardware QWERTY keyboard is attached at all times,
// which suppresses the on-screen keyboard for every text field system-wide while
// the controller is connected — the gamepad already exposes its own ABS_HAT dpad,
// so the sidecar doesn't need this trick, only the small MOUSE_KEYS set used by
// back-paddle key mappings.
static int create_keyboard_fd(uint16_t vid, uint16_t pid, bool full_alpha) {
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { LOGE("open /dev/uinput (kbd) failed: %s", strerror(errno)); return -1; }
    if (set_bit_or_log(fd, UI_SET_EVBIT, EV_KEY, "kbd EV_KEY") < 0) goto fail;
    if (set_bit_or_log(fd, UI_SET_EVBIT, EV_SYN, "kbd EV_SYN") < 0) goto fail;
    for (int i = 0; i < MOUSE_KEY_COUNT; i++) {
        if (set_bit_or_log(fd, UI_SET_KEYBIT, MOUSE_KEYS[i], "MOUSE_KEY") < 0) goto fail;
    }
    if (full_alpha) {
        // Declare the full alphabet + digits so Android's EventHub classifies this
        // as INPUT_DEVICE_CLASS_ALPHAKEY (cheap test: KEY_Q present).
        //
        // Also declare KEY_SELECT (Linux 353) — Generic.kl maps it to DPAD_CENTER,
        // which is the missing 5th key needed for INPUT_DEVICE_CLASS_DPAD. Without
        // DPAD class the source is SOURCE_KEYBOARD only, and the Leanback IME on
        // Android TV source-filters DPAD navigation to SOURCE_DPAD — that's why
        // arrow presses worked outside the IME but not on the soft keyboard.
        const int alpha_keys[] = {
            KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J,
            KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
            KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
            KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
            KEY_LEFTSHIFT, KEY_RIGHTSHIFT, KEY_LEFTCTRL, KEY_LEFTALT, KEY_CAPSLOCK,
            KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_SEMICOLON, KEY_APOSTROPHE,
            KEY_MINUS, KEY_EQUAL,
            KEY_SELECT,  // → AKEYCODE_DPAD_CENTER, completes DPAD classification
        };
        for (int k : alpha_keys) {
            if (set_bit_or_log(fd, UI_SET_KEYBIT, k, "alpha KEY") < 0) goto fail;
        }
    }
    // PID +1 keeps a stable, distinct identity vs the mouse half
    if (finalize_device(fd, vid, (uint16_t)(pid + 1), "Steam Controller Keyboard", 0) < 0) goto fail;
    return fd;
fail:
    close(fd);
    return -1;
}

static void destroy_devices() {
    bool destroyed = false;
    g_uhid_running.store(false);
    if (g_uhid_event_thread.joinable()) {
        g_uhid_event_thread.join();
    }
    if (g_fd_gamepad >= 0) {
        struct uhid_event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = UHID_DESTROY;
        uhid_write(g_fd_gamepad, &ev);
        close(g_fd_gamepad);
        g_fd_gamepad = -1;
        destroyed = true;
    }
    if (g_fd_mouse >= 0) {
        ioctl(g_fd_mouse, UI_DEV_DESTROY);
        close(g_fd_mouse);
        g_fd_mouse = -1;
        destroyed = true;
    }
    if (g_fd_kbd >= 0) {
        ioctl(g_fd_kbd, UI_DEV_DESTROY);
        close(g_fd_kbd);
        g_fd_kbd = -1;
        destroyed = true;
    }
    // Any cached delta-state belonged to the destroyed device — reset.
    g_last_mouse_buttons = 0;
    g_last_kbd_keys = 0;
    g_pending_strong.store(-1);
    g_pending_weak.store(-1);
    if (destroyed) {
        struct timespec ts = { 0, 80 * 1000 * 1000 };  // 80ms
        nanosleep(&ts, nullptr);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_createDevice(JNIEnv*, jclass, jint profileId) {
    const gamepad_profile* prof = find_profile(profileId);
    LOGI("createDevice: profile=%d (mouse_mode=%d)", prof->id, prof->mouse_mode ? 1 : 0);

    destroy_devices();

    if (prof->mouse_mode) {
        // Desktop: just mouse + keyboard, no gamepad.
        int mouse_fd = create_mouse_fd(prof->vid, prof->pid);
        if (mouse_fd < 0) return JNI_FALSE;
        int kbd_fd = create_keyboard_fd(prof->vid, prof->pid, /*full_alpha=*/true);
        if (kbd_fd < 0) {
            ioctl(mouse_fd, UI_DEV_DESTROY);
            close(mouse_fd);
            return JNI_FALSE;
        }
        g_fd_mouse = mouse_fd;
        g_fd_kbd   = kbd_fd;
        LOGI("Desktop devices created — mouse fd=%d, kbd fd=%d", mouse_fd, kbd_fd);
        return JNI_TRUE;
    }

    // Gamepad path — /dev/uhid virtual Xbox Wireless Controller (BUS_BLUETOOTH, 0x045E:0x02FD).
    int fd = open("/dev/uhid", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        LOGE("open /dev/uhid failed: %s", strerror(errno));
        return JNI_FALSE;
    }

    struct uhid_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = UHID_CREATE2;
    strncpy(reinterpret_cast<char*>(ev.u.create2.name), XBOX_UHID_NAME, sizeof(ev.u.create2.name) - 1);
    ev.u.create2.bus     = XBOX_UHID_BUS;     // BUS_BLUETOOTH (0x05)
    ev.u.create2.vendor  = XBOX_UHID_VENDOR;  // 0x045E (Microsoft)
    ev.u.create2.product = XBOX_UHID_PRODUCT; // 0x02FD (Xbox Wireless Controller)
    ev.u.create2.version = XBOX_UHID_VERSION; // 0x0903
    ev.u.create2.country = 0;
    ev.u.create2.rd_size = sizeof(XBOX_WIRELESS_HID_DESCRIPTOR);
    memcpy(ev.u.create2.rd_data, XBOX_WIRELESS_HID_DESCRIPTOR, sizeof(XBOX_WIRELESS_HID_DESCRIPTOR));

    if (uhid_write(fd, &ev) < 0) {
        close(fd);
        return JNI_FALSE;
    }

    g_pending_strong.store(-1);
    g_pending_weak.store(-1);
    g_fd_gamepad = fd;
    g_uhid_running.store(true);
    g_uhid_event_thread = std::thread(uhid_event_loop, fd);

    LOGI("UHID Xbox Wireless Controller created (bus=0x%04X vid=0x%04X pid=0x%04X ver=0x%04X rd=%zu), fd=%d",
         XBOX_UHID_BUS, XBOX_UHID_VENDOR, XBOX_UHID_PRODUCT, XBOX_UHID_VERSION,
         sizeof(XBOX_WIRELESS_HID_DESCRIPTOR), fd);

    // Sidecar mouse + keyboard — non-fatal if either fails (gamepad still works).
    g_fd_mouse = create_mouse_fd(XBOX_UHID_VENDOR, (uint16_t)(XBOX_UHID_PRODUCT + 0x100));
    if (g_fd_mouse < 0) {
        LOGI("Sidecar mouse unavailable (non-fatal)");
    }
    g_fd_kbd = create_keyboard_fd(XBOX_UHID_VENDOR, (uint16_t)(XBOX_UHID_PRODUCT + 0x200), /*full_alpha=*/false);
    if (g_fd_kbd < 0) {
        LOGI("Sidecar keyboard unavailable (non-fatal)");
    }
    LOGI("Gamepad devices ready — uhid=%d, mouse=%d, kbd=%d", g_fd_gamepad, g_fd_mouse, g_fd_kbd);
    return JNI_TRUE;
}

// Sticks are declared unsigned 0..65535 centered at 32768 (matches the real Xbox One S
// layout + keeps the 02fd.kl flat at its hardware-consistent 12.5%). The right stick is
// emitted twice: as Z/Rz and duplicated as Rx/Ry, so AXIS_RX/AXIS_RY exist for games.
static inline uint16_t stick_s16_to_u16(jint v) {
    int32_t clamped = std::clamp((int32_t)v, -32768, 32767);
    return static_cast<uint16_t>(clamped + 32768);
}

static inline uint16_t trigger_u8_to_u10(jint v) {
    int32_t clamped = std::clamp((int32_t)v, 0, 255);
    return static_cast<uint16_t>((clamped * 1023 + 127) / 255);
}

static inline uint8_t dpad_to_hat(jint dpadX, jint dpadY) {
    // 0 = neutral, 1..8 clockwise starting at North (dpadY < 0 = Up, dpadY > 0 = Down)
    if (dpadY < 0) {
        if (dpadX > 0) return 2; // NE
        if (dpadX < 0) return 8; // NW
        return 1;                // N
    }
    if (dpadY > 0) {
        if (dpadX > 0) return 4; // SE
        if (dpadX < 0) return 6; // SW
        return 5;                // S
    }
    if (dpadX > 0) return 3;     // E
    if (dpadX < 0) return 7;     // W
    return 0;                    // Neutral
}

extern "C" JNIEXPORT void JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_sendFrame(
        JNIEnv*, jclass,
        jint buttons,
        jint lx, jint ly, jint rx, jint ry,
        jint lt, jint rt,
        jint dpadX, jint dpadY) {
    if (g_fd_gamepad < 0) return;

    const uint16_t lx_u16 = stick_s16_to_u16(lx);
    const uint16_t ly_u16 = stick_s16_to_u16(ly);
    const uint16_t rx_u16 = stick_s16_to_u16(rx);
    const uint16_t ry_u16 = stick_s16_to_u16(ry);
    const uint16_t lt_u10 = trigger_u8_to_u10(lt);
    const uint16_t rt_u10 = trigger_u8_to_u10(rt);
    const uint8_t  hat    = dpad_to_hat(dpadX, dpadY);

    // Map XboxButtons bitmask (XboxDescriptor.kt) to 0x045E:0x02FD HID button bits:
    //   XboxButtons: 0=A, 1=B, 2=X, 3=Y, 4=LB, 5=RB, 6=SELECT(View), 7=START(Menu), 8=MODE(Guide), 9=THUMBL, 10=THUMBR
    //   HID 0x02FD:  bit0=A(304), bit1=B(305), bit3=X(307), bit4=Y(308),
    //                bit6=LB(310), bit7=RB(311), bit11=START(315), bit12=MODE(316),
    //                bit13=THUMBL(317), bit14=THUMBR(318); Consumer AC Back (byte 20 bit 0) = SELECT/View(158).
    uint16_t hid_btns = 0;
    if (buttons & (1 << 0))  hid_btns |= (1u << 0);  // A
    if (buttons & (1 << 1))  hid_btns |= (1u << 1);  // B
    if (buttons & (1 << 2))  hid_btns |= (1u << 3);  // X
    if (buttons & (1 << 3))  hid_btns |= (1u << 4);  // Y
    if (buttons & (1 << 4))  hid_btns |= (1u << 6);  // LB
    if (buttons & (1 << 5))  hid_btns |= (1u << 7);  // RB
    if (buttons & (1 << 7))  hid_btns |= (1u << 11); // Menu / Start
    if (buttons & (1 << 8))  hid_btns |= (1u << 12); // Xbox Guide / Mode
    if (buttons & (1 << 9))  hid_btns |= (1u << 13); // LS Click
    if (buttons & (1 << 10)) hid_btns |= (1u << 14); // RS Click
    const uint8_t ac_back = (buttons & (1 << 6)) ? 1 : 0; // View / Select

    // New report layout (21 bytes): LX, LY, RX(Z), RY(Rz), RX(Rx), RY(Ry), LT10, RT10, hat, btns, ACBack
    uint8_t report[21];
    report[0]  = 0x01; // Report ID 1
    report[1]  = (uint8_t)(lx_u16 & 0xFF);
    report[2]  = (uint8_t)((lx_u16 >> 8) & 0xFF);
    report[3]  = (uint8_t)(ly_u16 & 0xFF);
    report[4]  = (uint8_t)((ly_u16 >> 8) & 0xFF);
    report[5]  = (uint8_t)(rx_u16 & 0xFF);   // Z  (right stick X)
    report[6]  = (uint8_t)((rx_u16 >> 8) & 0xFF);
    report[7]  = (uint8_t)(ry_u16 & 0xFF);   // Rz (right stick Y)
    report[8]  = (uint8_t)((ry_u16 >> 8) & 0xFF);
    report[9]  = (uint8_t)(rx_u16 & 0xFF);   // Rx duplicate
    report[10] = (uint8_t)((rx_u16 >> 8) & 0xFF);
    report[11] = (uint8_t)(ry_u16 & 0xFF);   // Ry duplicate
    report[12] = (uint8_t)((ry_u16 >> 8) & 0xFF);
    report[13] = (uint8_t)(lt_u10 & 0xFF);
    report[14] = (uint8_t)((lt_u10 >> 8) & 0x03);
    report[15] = (uint8_t)(rt_u10 & 0xFF);
    report[16] = (uint8_t)((rt_u10 >> 8) & 0x03);
    report[17] = hat & 0x0F;
    report[18] = (uint8_t)(hid_btns & 0xFF);
    report[19] = (uint8_t)((hid_btns >> 8) & 0x7F);
    report[20] = ac_back;

    struct uhid_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = UHID_INPUT2;
    ev.u.input2.size = sizeof(report);
    memcpy(ev.u.input2.data, report, sizeof(report));
    uhid_write(g_fd_gamepad, &ev);
}

// Returns latest rumble magnitudes [strong, weak] (0..65535) received from UHID_OUTPUT,
// or null if no rumble event is pending.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_pollFFEvent(JNIEnv* env, jclass) {
    if (g_fd_gamepad < 0) return nullptr;

    int32_t strong = g_pending_strong.exchange(-1);
    int32_t weak   = g_pending_weak.exchange(-1);
    if (strong < 0) return nullptr;
    if (weak < 0) weak = 0;

    jintArray result = env->NewIntArray(2);
    jint vals[2] = { strong, weak };
    env->SetIntArrayRegion(result, 0, 2, vals);
    return result;
}

// Mouse + keyboard frame. `relX`/`relY` are mouse motion deltas, `scrollY` is wheel ticks,
// `keys` is a bitmask: bits 0..MOUSE_KEY_COUNT-1 = MOUSE_KEYS entries (routed to the
// keyboard fd), bits 15/16/17 = BTN_LEFT/RIGHT/MIDDLE (routed to the mouse fd).
//
// Only writes EV_KEY events when the bit actually changes, and only writes SYN_REPORT
// on a fd that emitted at least one event this frame. This is required for IME focus:
// if the mouse fd reports every frame (300Hz), Android keeps the cursor "active" and
// routes DPAD events to it instead of the focused IME view.
extern "C" JNIEXPORT void JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_sendMouseFrame(
        JNIEnv*, jclass, jint relX, jint relY, jint scrollY, jint keys) {
    // Bit 16/17/18 of `keys` = BTN_LEFT/RIGHT/MIDDLE; bits 0..MOUSE_KEY_COUNT-1 = keyboard keys.
    const int mouse_bits = keys & ((1 << 16) | (1 << 17) | (1 << 18));
    const int kbd_bits   = keys & ((1 << MOUSE_KEY_COUNT) - 1);

    // Mouse fd: motion + button edges
    if (g_fd_mouse >= 0) {
        bool any_event = false;
        const int btn_changed = mouse_bits ^ g_last_mouse_buttons;
        if (btn_changed & (1 << 16)) { write_event(g_fd_mouse, EV_KEY, BTN_LEFT,   (mouse_bits >> 16) & 1); any_event = true; }
        if (btn_changed & (1 << 17)) { write_event(g_fd_mouse, EV_KEY, BTN_RIGHT,  (mouse_bits >> 17) & 1); any_event = true; }
        if (btn_changed & (1 << 18)) { write_event(g_fd_mouse, EV_KEY, BTN_MIDDLE, (mouse_bits >> 18) & 1); any_event = true; }
        if (relX != 0)    { write_event(g_fd_mouse, EV_REL, REL_X,     relX);    any_event = true; }
        if (relY != 0)    { write_event(g_fd_mouse, EV_REL, REL_Y,     relY);    any_event = true; }
        if (scrollY != 0) { write_event(g_fd_mouse, EV_REL, REL_WHEEL, scrollY); any_event = true; }
        if (any_event) {
            write_event(g_fd_mouse, EV_SYN, SYN_REPORT, 0);
            g_last_mouse_buttons = mouse_bits;
        }
    }

    // Keyboard fd: only emit on bit change
    if (g_fd_kbd >= 0) {
        const int kbd_changed = kbd_bits ^ g_last_kbd_keys;
        if (kbd_changed != 0) {
            for (int i = 0; i < MOUSE_KEY_COUNT; i++) {
                if (kbd_changed & (1 << i)) {
                    write_event(g_fd_kbd, EV_KEY, MOUSE_KEYS[i], (kbd_bits >> i) & 1);
                }
            }
            write_event(g_fd_kbd, EV_SYN, SYN_REPORT, 0);
            g_last_kbd_keys = kbd_bits;
        }
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_destroy(JNIEnv*, jclass) {
    destroy_devices();
    LOGI("Virtual devices destroyed");
}

// ─── Native Evdev Reader for Generic Bluetooth Controllers ───────────────────

static JavaVM* g_jvm = nullptr;
static jobject g_listener_ref = nullptr;
static std::atomic<bool> g_evdev_running{false};
static std::thread g_evdev_thread;
static std::string g_target_device_filter = "ANY";

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

static void stop_evdev_reader_internal() {
    g_evdev_running.store(false);
    if (g_evdev_thread.joinable()) {
        g_evdev_thread.join();
    }
    if (g_listener_ref && g_jvm) {
        JNIEnv* env = nullptr;
        if (g_jvm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK && env) {
            env->DeleteGlobalRef(g_listener_ref);
        }
        g_listener_ref = nullptr;
    }
}

static bool contains_ic(const std::string& haystack, const std::string& needle) {
    if (needle.empty() || needle == "ANY") return true;
    std::string h_clean = haystack;
    std::string n_clean = needle;
    h_clean.erase(std::remove(h_clean.begin(), h_clean.end(), ':'), h_clean.end());
    n_clean.erase(std::remove(n_clean.begin(), n_clean.end(), ':'), n_clean.end());

    auto it = std::search(
        h_clean.begin(), h_clean.end(),
        n_clean.begin(), n_clean.end(),
        [](char c1, char c2) {
            return std::tolower(static_cast<unsigned char>(c1)) ==
                   std::tolower(static_cast<unsigned char>(c2));
        }
    );
    if (it != h_clean.end()) return true;

    auto it_raw = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](char c1, char c2) {
            return std::tolower(static_cast<unsigned char>(c1)) ==
                   std::tolower(static_cast<unsigned char>(c2));
        }
    );
    return it_raw != haystack.end();
}

static int32_t scale_axis(int32_t val, int32_t srcMin, int32_t srcMax, int32_t dstMin, int32_t dstMax) {
    if (srcMax <= srcMin) return dstMin;
    float norm = (float)(val - srcMin) / (float)(srcMax - srcMin);
    norm = std::max(0.0f, std::min(1.0f, norm));
    return dstMin + (int32_t)(norm * (float)(dstMax - dstMin));
}

static void evdev_reader_thread_func() {
    JNIEnv* env = nullptr;
    if (!g_jvm || g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
        LOGE("evdev_reader: AttachCurrentThread failed");
        return;
    }

    jclass listenerClass = env->GetObjectClass(g_listener_ref);
    if (!listenerClass) {
        LOGE("evdev_reader: GetObjectClass failed");
        g_jvm->DetachCurrentThread();
        return;
    }
    jmethodID onFrameMethod = env->GetMethodID(listenerClass, "onInputFrame", "([B)V");
    if (!onFrameMethod) {
        LOGE("evdev_reader: GetMethodID onInputFrame failed");
        g_jvm->DetachCurrentThread();
        return;
    }

    struct EvdevFd {
        int fd;
        std::string path;
        std::string name;
        struct input_absinfo abs_x{};
        struct input_absinfo abs_y{};
        struct input_absinfo abs_rx{};
        struct input_absinfo abs_ry{};
        struct input_absinfo abs_z{};
        struct input_absinfo abs_rz{};
        struct input_absinfo abs_brake{};
        struct input_absinfo abs_gas{};
        bool has_rx{false};
        bool has_ry{false};
    };

    std::vector<EvdevFd> open_fds;

    uint32_t cur_buttons = 0;
    int16_t cur_lx = 0, cur_ly = 0, cur_rx = 0, cur_ry = 0;
    uint16_t cur_lt = 0, cur_rt = 0;
    uint8_t seq = 0;

    auto send_report = [&]() {
        uint8_t report[40] = {0};
        report[0] = 0x45; // REPORT_STATE
        report[1] = seq++;

        report[2] = (uint8_t)(cur_buttons & 0xFF);
        report[3] = (uint8_t)((cur_buttons >> 8) & 0xFF);
        report[4] = (uint8_t)((cur_buttons >> 16) & 0xFF);
        report[5] = (uint8_t)((cur_buttons >> 24) & 0xFF);

        report[6] = (uint8_t)(cur_lt & 0xFF);
        report[7] = (uint8_t)((cur_lt >> 8) & 0xFF);
        report[8] = (uint8_t)(cur_rt & 0xFF);
        report[9] = (uint8_t)((cur_rt >> 8) & 0xFF);

        report[10] = (uint8_t)(cur_lx & 0xFF);
        report[11] = (uint8_t)((cur_lx >> 8) & 0xFF);
        report[12] = (uint8_t)(cur_ly & 0xFF);
        report[13] = (uint8_t)((cur_ly >> 8) & 0xFF);
        report[14] = (uint8_t)(cur_rx & 0xFF);
        report[15] = (uint8_t)((cur_rx >> 8) & 0xFF);
        report[16] = (uint8_t)(cur_ry & 0xFF);
        report[17] = (uint8_t)((cur_ry >> 8) & 0xFF);

        jbyteArray jarr = env->NewByteArray(40);
        if (jarr) {
            env->SetByteArrayRegion(jarr, 0, 40, (const jbyte*)report);
            env->CallVoidMethod(g_listener_ref, onFrameMethod, jarr);
            env->DeleteLocalRef(jarr);
        }
    };

    auto rescan_devices = [&]() {
        for (auto it = open_fds.begin(); it != open_fds.end(); ) {
            if (it->fd < 0) {
                it = open_fds.erase(it);
            } else {
                ++it;
            }
        }

        DIR* dir = opendir("/dev/input");
        if (!dir) return;

        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) {
            if (strncmp(entry->d_name, "event", 5) != 0) continue;

            std::string path = std::string("/dev/input/") + entry->d_name;

            bool already_open = false;
            for (const auto& dev : open_fds) {
                if (dev.path == path) { already_open = true; break; }
            }
            if (already_open) continue;

            int fd = open(path.c_str(), O_RDWR | O_NONBLOCK);
            if (fd < 0) fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
            if (fd < 0) continue;

            char dev_name[256] = "Unknown";
            char dev_uniq[256] = "";
            struct input_id dev_id{};
            ioctl(fd, EVIOCGNAME(sizeof(dev_name) - 1), dev_name);
            ioctl(fd, EVIOCGUNIQ(sizeof(dev_uniq) - 1), dev_uniq);
            ioctl(fd, EVIOCGID, &dev_id);

            std::string name_str(dev_name);
            std::string uniq_str(dev_uniq);

            // Never grab our own virtual UHID Xbox Wireless Controller or sidecar uinput devices.
            bool is_virtual_uhid = (dev_id.bustype == XBOX_UHID_BUS &&
                                    dev_id.vendor  == XBOX_UHID_VENDOR &&
                                    dev_id.product == XBOX_UHID_PRODUCT);
            if (is_virtual_uhid ||
                name_str.find("Xbox Wireless Controller") != std::string::npos ||
                name_str.find("Steam Controller") != std::string::npos ||
                name_str.find("Microsoft X-Box") != std::string::npos ||
                name_str.find("Sony Interactive") != std::string::npos ||
                name_str.find("uinput") != std::string::npos) {
                close(fd);
                continue;
            }

            uint8_t evtype_bitmask[EV_MAX / 8 + 1] = {0};
            if (ioctl(fd, EVIOCGBIT(0, sizeof(evtype_bitmask)), evtype_bitmask) < 0) {
                close(fd);
                continue;
            }
            bool has_key = (evtype_bitmask[EV_KEY / 8] & (1 << (EV_KEY % 8))) != 0;
            bool has_abs = (evtype_bitmask[EV_ABS / 8] & (1 << (EV_ABS % 8))) != 0;
            if (!has_key && !has_abs) {
                close(fd);
                continue;
            }

            bool is_powera = (dev_id.vendor == POWERA_VENDOR_ID);
            if (g_target_device_filter != "ANY" && !is_powera) {
                bool match_uniq = !uniq_str.empty() && contains_ic(uniq_str, g_target_device_filter);
                bool match_name = !name_str.empty() && contains_ic(name_str, g_target_device_filter);
                if (!match_uniq && !match_name) {
                    close(fd);
                    continue;
                }
            }

            if (ioctl(fd, EVIOCGRAB, 1) == 0) {
                LOGI("EVIOCGRAB success on %s (\"%s\" bus=0x%04X vid=0x%04X pid=0x%04X) - input grabbed exclusively",
                     path.c_str(), name_str.c_str(), dev_id.bustype, dev_id.vendor, dev_id.product);
            } else {
                LOGI("EVIOCGRAB non-fatal warning on %s (\"%s\"): %s", path.c_str(), name_str.c_str(), strerror(errno));
            }

            EvdevFd dev;
            dev.fd = fd;
            dev.path = path;
            dev.name = name_str;

            uint8_t abs_bitmask[ABS_MAX / 8 + 1] = {0};
            ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bitmask)), abs_bitmask);
            dev.has_rx = (abs_bitmask[ABS_RX / 8] & (1 << (ABS_RX % 8))) != 0;
            dev.has_ry = (abs_bitmask[ABS_RY / 8] & (1 << (ABS_RY % 8))) != 0;

            if (ioctl(fd, EVIOCGABS(ABS_X), &dev.abs_x) < 0) dev.abs_x = {0, -32768, 32767, 0, 0, 0};
            if (ioctl(fd, EVIOCGABS(ABS_Y), &dev.abs_y) < 0) dev.abs_y = {0, -32768, 32767, 0, 0, 0};
            if (ioctl(fd, EVIOCGABS(ABS_RX), &dev.abs_rx) < 0) dev.abs_rx = {0, -32768, 32767, 0, 0, 0};
            if (ioctl(fd, EVIOCGABS(ABS_RY), &dev.abs_ry) < 0) dev.abs_ry = {0, -32768, 32767, 0, 0, 0};
            if (ioctl(fd, EVIOCGABS(ABS_Z), &dev.abs_z) < 0) dev.abs_z = {0, 0, 255, 0, 0, 0};
            if (ioctl(fd, EVIOCGABS(ABS_RZ), &dev.abs_rz) < 0) dev.abs_rz = {0, 0, 255, 0, 0, 0};
            ioctl(fd, EVIOCGABS(ABS_BRAKE), &dev.abs_brake);
            ioctl(fd, EVIOCGABS(ABS_GAS), &dev.abs_gas);

            LOGI("evdev_reader opened: %s (\"%s\") fd=%d", path.c_str(), name_str.c_str(), fd);
            open_fds.push_back(dev);
            send_report();
        }
        closedir(dir);
    };

    rescan_devices();

    uint64_t last_rescan_ms = 0;
    uint64_t last_stream_ms = 0;

    while (g_evdev_running.load()) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_ms = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;

        if (open_fds.empty() || (now_ms - last_rescan_ms) > 2000) {
            rescan_devices();
            last_rescan_ms = now_ms;
        }

        if (open_fds.empty()) {
            struct timespec req = {0, 100 * 1000 * 1000};
            nanosleep(&req, nullptr);
            continue;
        }

        std::vector<struct pollfd> pfds;
        for (const auto& dev : open_fds) {
            struct pollfd pfd;
            pfd.fd = dev.fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            pfds.push_back(pfd);
        }

        int poll_res = poll(pfds.data(), (nfds_t)pfds.size(), 10);
        bool state_changed = false;

        if (poll_res > 0) {
            for (size_t i = 0; i < pfds.size(); i++) {
                if (!(pfds[i].revents & POLLIN)) {
                    if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                        ioctl(open_fds[i].fd, EVIOCGRAB, 0);
                        close(open_fds[i].fd);
                        open_fds[i].fd = -1;
                    }
                    continue;
                }

                struct input_event evs[32];
                ssize_t rd = read(open_fds[i].fd, evs, sizeof(evs));
                if (rd < (ssize_t)sizeof(struct input_event)) {
                    if (rd < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                    ioctl(open_fds[i].fd, EVIOCGRAB, 0);
                    close(open_fds[i].fd);
                    open_fds[i].fd = -1;
                    continue;
                }

                size_t count = rd / sizeof(struct input_event);
                auto& dev = open_fds[i];

                for (size_t k = 0; k < count; k++) {
                    const auto& ev = evs[k];

                    if (ev.type == EV_KEY) {
                        uint32_t mask = 0;
                        switch (ev.code) {
                            case BTN_SOUTH: case 288: mask = 0x00000001; break; // A / BTN_TRIGGER / BTN_SOUTH
                            case BTN_EAST:  case 289: mask = 0x00000002; break; // B / BTN_THUMB / BTN_EAST
                            case BTN_NORTH: case 290: case 306: mask = 0x00000004; break; // X / BTN_THUMB2 / BTN_C / BTN_NORTH
                            case BTN_WEST:  case 291: case 309: mask = 0x00000008; break; // Y / BTN_TOP / BTN_Z / BTN_WEST
                            case BTN_TL:    case 292: mask = 0x00080000; break; // LB / BTN_TOP2 / BTN_TL
                            case BTN_TR:    case 293: mask = 0x00000200; break; // RB / BTN_PINKIE / BTN_TR
                            case BTN_TL2:   case 294: mask = 0x08000000; break; // LT_FULL / BTN_BASE / BTN_TL2
                            case BTN_TR2:   case 295: mask = 0x00800000; break; // RT_FULL / BTN_BASE2 / BTN_TR2
                            case BTN_SELECT:case 296: case 158: mask = 0x00004000; break; // VIEW / BTN_BASE3 / BTN_SELECT / KEY_BACK
                            case BTN_START: case 297: case 28:  mask = 0x00000040; break; // MENU / BTN_BASE4 / BTN_START / KEY_ENTER
                            case BTN_MODE:  case 172: mask = 0x00010000; break; // STEAM / GUIDE / BTN_MODE / KEY_HOMEPAGE
                            case BTN_THUMBL:case 298: mask = 0x00008000; break; // LS / BTN_BASE5 / BTN_THUMBL
                            case BTN_THUMBR:case 299: mask = 0x00000020; break; // RS / BTN_BASE6 / BTN_THUMBR
                            case KEY_UP: case 544:    mask = 0x00002000; break; // DPAD_UP
                            case KEY_DOWN: case 545:  mask = 0x00000400; break; // DPAD_DOWN
                            case KEY_LEFT: case 546:  mask = 0x00001000; break; // DPAD_LEFT
                            case KEY_RIGHT: case 547: mask = 0x00000800; break; // DPAD_RIGHT
                            default: break;
                        }

                        if (mask != 0) {
                            if (ev.value) cur_buttons |= mask;
                            else cur_buttons &= ~mask;
                            state_changed = true;
                        }
                    } else if (ev.type == EV_ABS) {
                        switch (ev.code) {
                            case ABS_X:
                                cur_lx = (int16_t)scale_axis(ev.value, dev.abs_x.minimum, dev.abs_x.maximum, -32767, 32767);
                                state_changed = true;
                                break;
                            case ABS_Y: {
                                int32_t s = scale_axis(ev.value, dev.abs_y.minimum, dev.abs_y.maximum, -32767, 32767);
                                cur_ly = (int16_t)(-s);
                                state_changed = true;
                                break;
                            }
                            case ABS_RX:
                                cur_rx = (int16_t)scale_axis(ev.value, dev.abs_rx.minimum, dev.abs_rx.maximum, -32767, 32767);
                                state_changed = true;
                                break;
                            case ABS_RY: {
                                int32_t s = scale_axis(ev.value, dev.abs_ry.minimum, dev.abs_ry.maximum, -32767, 32767);
                                cur_ry = (int16_t)(-s);
                                state_changed = true;
                                break;
                            }
                            case ABS_Z:
                                if (!dev.has_rx) {
                                    cur_rx = (int16_t)scale_axis(ev.value, dev.abs_z.minimum, dev.abs_z.maximum, -32767, 32767);
                                } else {
                                    cur_lt = (uint16_t)scale_axis(ev.value, dev.abs_z.minimum, dev.abs_z.maximum, 0, 32767);
                                    if (cur_lt > 16384) cur_buttons |= 0x08000000; else cur_buttons &= ~0x08000000;
                                }
                                state_changed = true;
                                break;
                            case ABS_RZ:
                                if (!dev.has_ry) {
                                    int32_t s = scale_axis(ev.value, dev.abs_rz.minimum, dev.abs_rz.maximum, -32767, 32767);
                                    cur_ry = (int16_t)(-s);
                                } else {
                                    cur_rt = (uint16_t)scale_axis(ev.value, dev.abs_rz.minimum, dev.abs_rz.maximum, 0, 32767);
                                    if (cur_rt > 16384) cur_buttons |= 0x00800000; else cur_buttons &= ~0x00800000;
                                }
                                state_changed = true;
                                break;
                            case ABS_BRAKE:
                                cur_lt = (uint16_t)scale_axis(ev.value, dev.abs_brake.minimum, dev.abs_brake.maximum, 0, 32767);
                                if (cur_lt > 16384) cur_buttons |= 0x08000000; else cur_buttons &= ~0x08000000;
                                state_changed = true;
                                break;
                            case ABS_GAS:
                                cur_rt = (uint16_t)scale_axis(ev.value, dev.abs_gas.minimum, dev.abs_gas.maximum, 0, 32767);
                                if (cur_rt > 16384) cur_buttons |= 0x00800000; else cur_buttons &= ~0x00800000;
                                state_changed = true;
                                break;
                            case ABS_HAT0X:
                                if (ev.value < 0) {
                                    cur_buttons |= 0x00001000;  // DPAD_LEFT
                                    cur_buttons &= ~0x00000800; // DPAD_RIGHT
                                } else if (ev.value > 0) {
                                    cur_buttons |= 0x00000800;  // DPAD_RIGHT
                                    cur_buttons &= ~0x00001000; // DPAD_LEFT
                                } else {
                                    cur_buttons &= ~(0x00001000 | 0x00000800);
                                }
                                state_changed = true;
                                break;
                            case ABS_HAT0Y:
                                if (ev.value < 0) {
                                    cur_buttons |= 0x00002000;  // DPAD_UP
                                    cur_buttons &= ~0x00000400; // DPAD_DOWN
                                } else if (ev.value > 0) {
                                    cur_buttons |= 0x00000400;  // DPAD_DOWN
                                    cur_buttons &= ~0x00002000; // DPAD_UP
                                } else {
                                    cur_buttons &= ~(0x00002000 | 0x00000400);
                                }
                                state_changed = true;
                                break;
                            default: break;
                        } // switch ev.code
                    } // else if EV_ABS
                } // for k
            } // for i
        } // if poll_res > 0

        // Stream state every ~10ms (100Hz) when active or on state change
        if (state_changed || (now_ms - last_stream_ms) >= 10) {
            send_report();
            last_stream_ms = now_ms;
        }
    } // while g_evdev_running

    for (auto& dev : open_fds) {
        if (dev.fd >= 0) {
            ioctl(dev.fd, EVIOCGRAB, 0);
            close(dev.fd);
        }
    }
    open_fds.clear();

    g_jvm->DetachCurrentThread();
}

extern "C" JNIEXPORT void JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_startEvdevReader(
        JNIEnv* env, jclass, jobject listener, jstring deviceFilter) {
    stop_evdev_reader_internal();

    if (!listener) return;
    g_listener_ref = env->NewGlobalRef(listener);
    if (deviceFilter) {
        const char* str = env->GetStringUTFChars(deviceFilter, nullptr);
        g_target_device_filter = str ? str : "ANY";
        if (str) env->ReleaseStringUTFChars(deviceFilter, str);
    } else {
        g_target_device_filter = "ANY";
    }

    g_evdev_running.store(true);
    g_evdev_thread = std::thread(evdev_reader_thread_func);
    LOGI("startEvdevReader started (filter=\"%s\")", g_target_device_filter.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_virtualcontroller_android_uinput_UInputNative_stopEvdevReader(JNIEnv*, jclass) {
    stop_evdev_reader_internal();
    LOGI("stopEvdevReader stopped");
}

