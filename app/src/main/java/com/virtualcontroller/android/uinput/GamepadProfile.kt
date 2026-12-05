package com.virtualcontroller.android.uinput

enum class GamepadProfile(
    val id: Int,
    val displayName: String,
    val vid: Int,
    val pid: Int,
    val isMouseMode: Boolean = false,
    /**
     * Whether this emulated profile is offered on the home screen. The home screen is
     * focused on the "any supported controller → official Xbox Wireless / Xbox One
     * Wireless" flow, so only the two Xbox identities are listed there. The other
     * profiles stay reachable through game profiles and the notification cycle.
     */
    val isHomeChoice: Boolean = false
) {
    XBOX_360   (0, "Xbox Wireless Controller",        0x045E, 0x02FD, isHomeChoice = true),
    XBOX_ONE   (1, "Xbox One Wireless",               0x045E, 0x02FD, isHomeChoice = true),
    DUALSHOCK_4(2, "Sony DualShock 4",                0x054C, 0x05C4),
    DUALSENSE  (3, "Sony DualSense (PS5)",            0x054C, 0x0CE6),
    MOUSE      (4, "Desktop (mouse + keyboard)",      0x046D, 0xC077, isMouseMode = true);

    companion object {
        fun fromId(id: Int): GamepadProfile = values().firstOrNull { it.id == id } ?: XBOX_360
    }
}