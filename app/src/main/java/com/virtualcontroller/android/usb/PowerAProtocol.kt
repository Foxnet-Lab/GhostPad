package com.virtualcontroller.android.usb

import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.util.Log
import java.util.concurrent.atomic.AtomicInteger

/**
 * USB GIP (Xbox One / Series X|S Gaming Input Protocol) control commands for
 * wired PowerA Xbox controllers (VID 0x20D6, e.g. Advantage Wired XBGPSPWI).
 */
object PowerAProtocol {
    private const val TAG = "PowerAProtocol"
    private const val WRITE_TIMEOUT_MS = 100
    private val gipSeq = AtomicInteger(1)

    private fun nextSeq(): Byte = (gipSeq.getAndIncrement() and 0xFF).toByte()

    /**
     * Send GIP Power-On command so the controller begins streaming 0x20 input reports.
     * Standard Xbox One / Series X|S & PowerA wired GIP sequence:
     *   [0x05, 0x20, seq, 0x01, 0x00]
     */
    fun sendInit(conn: UsbDeviceConnection, epOut: UsbEndpoint?) {
        if (epOut == null) {
            Log.w(TAG, "sendInit skipped: no Interrupt OUT endpoint")
            return
        }
        val powerOn = byteArrayOf(0x05, 0x20, nextSeq(), 0x01, 0x00)
        val sent = conn.bulkTransfer(epOut, powerOn, powerOn.size, WRITE_TIMEOUT_MS)
        Log.i(TAG, "GIP power-on sent -> $sent bytes")
    }

    /**
     * Acknowledge a GIP 0x07 Guide button packet when the device sets the ACK-required flag (0x10).
     */
    fun sendGuideAck(conn: UsbDeviceConnection, epOut: UsbEndpoint?, seq: Byte) {
        if (epOut == null) return
        val ack = byteArrayOf(
            0x01, 0x20, seq, 0x09,
            0x00, 0x07, 0x20, 0x02,
            0x00, 0x00, 0x00, 0x00, 0x00
        )
        conn.bulkTransfer(epOut, ack, ack.size, WRITE_TIMEOUT_MS)
    }

    /**
     * Send GIP rumble command (0x09). Magnitudes are 0..65535 and scaled to GIP's 0..100 range.
     */
    fun sendRumble(conn: UsbDeviceConnection, epOut: UsbEndpoint?, strong: Int, weak: Int) {
        if (epOut == null) return
        val left = (strong * 100 / 65535).coerceIn(0, 100).toByte()
        val right = (weak * 100 / 65535).coerceIn(0, 100).toByte()
        val pkt = byteArrayOf(
            0x09, 0x00, nextSeq(), 0x09,
            0x00, 0x0F, 0x00, 0x00,
            left, right,
            0xFF.toByte(), 0x00, 0xEB.toByte()
        )
        conn.bulkTransfer(epOut, pkt, pkt.size, WRITE_TIMEOUT_MS)
    }
}
