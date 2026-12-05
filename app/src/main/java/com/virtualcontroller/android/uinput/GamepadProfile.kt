package com.virtualcontroller.android.uinput

/**
 * The emulated output presented to Android.
 *
 * Only two real outputs exist in the native layer:
 *  - [XBOX_WIRELESS]: the gamepad. Every gamepad profile id creates the same
 *    /dev/uhid "Xbox Wireless Controller" (BUS_BLUETOOTH, 0x045E:0x02FD) — see
 *    uinput_jni.cpp PROFILES[] — so there is exactly one gamepad identity, not
 *    four. Older builds shipped XBOX_ONE / DUALSHOCK_4 / DUALSENSE labels that
 *    all mapped to this same device; they were removed because they were
 *    misleading choices for a single emulation.
 *  - [MOUSE]: a desktop mouse + keyboard on /dev/uinput (Android TV / apps).
 *
 * Profile IDs are persisted (KEY_PROFILE_ID, named profiles) and passed to the
 * native PROFILES[] table, so they must stay stable. Unknown/stale ids fall
 * back to [XBOX_WIRELESS].
 */
enum class GamepadProfile(
    val id: Int,
    val displayName: String,
    val vid: Int,
    val pid: Int,
    val isMouseMode: Boolean = false
) {
    XBOX_WIRELESS(0, "Xbox Wireless Controller", 0x045E, 0x02FD),
    MOUSE        (4, "Desktop (mouse + keyboard)", 0x046D, 0xC077, isMouseMode = true);

    companion object {
        fun fromId(id: Int): GamepadProfile = values().firstOrNull { it.id == id } ?: XBOX_WIRELESS
    }
}