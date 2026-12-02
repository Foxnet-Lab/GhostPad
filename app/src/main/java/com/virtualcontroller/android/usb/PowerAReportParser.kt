package com.virtualcontroller.android.usb

import com.virtualcontroller.android.parser.Buttons
import com.virtualcontroller.android.parser.SteamControllerState

/**
 * Stateful USB report parser for wired PowerA Xbox controllers (VID 0x20D6).
 *
 * Supports:
 *  - Xbox One / Series X|S GIP input reports (command 0x20, >= 18 bytes)
 *  - GIP Guide button reports (command 0x07, >= 5 bytes)
 *  - GIP Announce packets (command 0x02) -> signals caller to send GIP power-on
 *  - Legacy Xbox 360 / XInput 20-byte input reports (0x00, 0x14, ...)
 */
class PowerAReportParser {

    sealed class Result {
        data class State(val state: SteamControllerState) : Result()
        data class GuideAck(val seq: Byte, val state: SteamControllerState) : Result()
        object NeedsInit : Result()
        object Ignored : Result()
    }

    private var lastState = SteamControllerState()
    private var guidePressed = false

    fun parse(raw: ByteArray): Result {
        if (raw.isEmpty()) return Result.Ignored
        val cmd = raw[0].toInt() and 0xFF

        // 1. GIP Input Report (0x20)
        if (cmd == 0x20 && raw.size >= 18) {
            val b4 = raw[4].toInt() and 0xFF
            val b5 = raw[5].toInt() and 0xFF

            var buttons = 0
            if ((b4 and 0x04) != 0) buttons = buttons or Buttons.MENU
            if ((b4 and 0x08) != 0) buttons = buttons or Buttons.VIEW
            if ((b4 and 0x10) != 0) buttons = buttons or Buttons.A
            if ((b4 and 0x20) != 0) buttons = buttons or Buttons.B
            if ((b4 and 0x40) != 0) buttons = buttons or Buttons.X
            if ((b4 and 0x80) != 0) buttons = buttons or Buttons.Y

            if ((b5 and 0x01) != 0) buttons = buttons or Buttons.DPAD_UP
            if ((b5 and 0x02) != 0) buttons = buttons or Buttons.DPAD_DOWN
            if ((b5 and 0x04) != 0) buttons = buttons or Buttons.DPAD_LEFT
            if ((b5 and 0x08) != 0) buttons = buttons or Buttons.DPAD_RIGHT
            if ((b5 and 0x10) != 0) buttons = buttons or Buttons.LB
            if ((b5 and 0x20) != 0) buttons = buttons or Buttons.RB
            if ((b5 and 0x40) != 0) buttons = buttons or Buttons.LS
            if ((b5 and 0x80) != 0) buttons = buttons or Buttons.RS
            if (guidePressed) buttons = buttons or Buttons.STEAM

            val ltRaw = readUInt16LE(raw, 6) and 0x03FF
            val rtRaw = readUInt16LE(raw, 8) and 0x03FF
            val lt = (ltRaw * 32767 / 1023).coerceIn(0, 32767)
            val rt = (rtRaw * 32767 / 1023).coerceIn(0, 32767)
            if (ltRaw > 512) buttons = buttons or Buttons.LT_FULL
            if (rtRaw > 512) buttons = buttons or Buttons.RT_FULL

            // GIP stick Y is positive-up, matching SteamControllerState's convention
            // (UInputGamepad negates Y before sending to Linux/HID positive-down).
            val state = SteamControllerState(
                buttons = buttons,
                leftTrigger = lt,
                rightTrigger = rt,
                leftJoyX = readInt16LE(raw, 10),
                leftJoyY = readInt16LE(raw, 12),
                rightJoyX = readInt16LE(raw, 14),
                rightJoyY = readInt16LE(raw, 16),
            )
            lastState = state
            return Result.State(state)
        }

        // 2. GIP Guide Button Status (0x07)
        if (cmd == 0x07 && raw.size >= 5) {
            guidePressed = (raw[4].toInt() and 0x01) != 0
            val updatedButtons = if (guidePressed) {
                lastState.buttons or Buttons.STEAM
            } else {
                lastState.buttons and Buttons.STEAM.inv()
            }
            val state = lastState.copy(buttons = updatedButtons)
            lastState = state
            val needsAck = (raw[1].toInt() and 0x10) != 0
            return if (needsAck) Result.GuideAck(raw[2], state) else Result.State(state)
        }

        // 3. GIP Announce (0x02) -> controller waiting for host power-on
        if (cmd == 0x02 && raw.size >= 4) {
            return Result.NeedsInit
        }

        // 4. Legacy XInput 20-byte input report (0x00, 0x14, ...)
        if (cmd == 0x00 && raw.size >= 20 && (raw[1].toInt() and 0xFF) == 0x14) {
            val b2 = raw[2].toInt() and 0xFF
            val b3 = raw[3].toInt() and 0xFF

            var buttons = 0
            if ((b2 and 0x01) != 0) buttons = buttons or Buttons.DPAD_UP
            if ((b2 and 0x02) != 0) buttons = buttons or Buttons.DPAD_DOWN
            if ((b2 and 0x04) != 0) buttons = buttons or Buttons.DPAD_LEFT
            if ((b2 and 0x08) != 0) buttons = buttons or Buttons.DPAD_RIGHT
            if ((b2 and 0x10) != 0) buttons = buttons or Buttons.MENU
            if ((b2 and 0x20) != 0) buttons = buttons or Buttons.VIEW
            if ((b2 and 0x40) != 0) buttons = buttons or Buttons.LS
            if ((b2 and 0x80) != 0) buttons = buttons or Buttons.RS

            if ((b3 and 0x01) != 0) buttons = buttons or Buttons.LB
            if ((b3 and 0x02) != 0) buttons = buttons or Buttons.RB
            if ((b3 and 0x04) != 0) buttons = buttons or Buttons.STEAM
            if ((b3 and 0x10) != 0) buttons = buttons or Buttons.A
            if ((b3 and 0x20) != 0) buttons = buttons or Buttons.B
            if ((b3 and 0x40) != 0) buttons = buttons or Buttons.X
            if ((b3 and 0x80) != 0) buttons = buttons or Buttons.Y

            val ltRaw = raw[4].toInt() and 0xFF
            val rtRaw = raw[5].toInt() and 0xFF
            val lt = (ltRaw * 32767 / 255).coerceIn(0, 32767)
            val rt = (rtRaw * 32767 / 255).coerceIn(0, 32767)
            if (ltRaw > 128) buttons = buttons or Buttons.LT_FULL
            if (rtRaw > 128) buttons = buttons or Buttons.RT_FULL

            val state = SteamControllerState(
                buttons = buttons,
                leftTrigger = lt,
                rightTrigger = rt,
                leftJoyX = readInt16LE(raw, 6),
                leftJoyY = readInt16LE(raw, 8),
                rightJoyX = readInt16LE(raw, 10),
                rightJoyY = readInt16LE(raw, 12),
            )
            lastState = state
            return Result.State(state)
        }

        return Result.Ignored
    }

    private fun readInt16LE(buf: ByteArray, offset: Int): Short {
        val lo = buf[offset].toInt() and 0xFF
        val hi = buf[offset + 1].toInt() and 0xFF
        return ((hi shl 8) or lo).toShort()
    }

    private fun readUInt16LE(buf: ByteArray, offset: Int): Int {
        val lo = buf[offset].toInt() and 0xFF
        val hi = buf[offset + 1].toInt() and 0xFF
        return (hi shl 8) or lo
    }
}
