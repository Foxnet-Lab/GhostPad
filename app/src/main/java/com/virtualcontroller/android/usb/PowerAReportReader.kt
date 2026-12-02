package com.virtualcontroller.android.usb

import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.util.Log
import com.virtualcontroller.android.parser.SteamControllerState
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.yield

/**
 * USB Interrupt IN reader for wired PowerA Xbox controllers (VID 0x20D6).
 * Sends GIP power-on initialization and parses GIP / XInput packets into SteamControllerState.
 */
class PowerAReportReader(
    private val connection: UsbDeviceConnection,
    private val endpointIn: UsbEndpoint,
    private val endpointOut: UsbEndpoint?,
    private val onReport: (SteamControllerState, ByteArray) -> Unit,
    private val onError: (String) -> Unit
) {
    private val TAG = "PowerAReportReader"
    private val BUF_SIZE = 64
    private val READ_TIMEOUT_MS = 100

    private val parser = PowerAReportParser()
    private var job: Job? = null
    private var totalReports = 0

    fun start(scope: CoroutineScope) {
        job = scope.launch(Dispatchers.IO) {
            PowerAProtocol.sendInit(connection, endpointOut)
            val buf = ByteArray(BUF_SIZE)
            Log.i(TAG, "PowerA read loop started on epIn=0x${endpointIn.address.toString(16)}")
            while (isActive) {
                val len = connection.bulkTransfer(endpointIn, buf, BUF_SIZE, READ_TIMEOUT_MS)
                when {
                    len > 0 -> {
                        totalReports++
                        val cmd = buf[0].toInt() and 0xFF
                        // DIAGNOSTIC hex dump: first 0x20 input reports + periodic samples
                        val wantDump = cmd == 0x20 && (totalReports <= 4 || totalReports % 500 == 0)
                        if (wantDump || totalReports == 1) {
                            val hex = buf.copyOf(len).joinToString(" ") { "%02X".format(it) }
                            Log.i(TAG, "PowerA raw[$totalReports]: len=$len cmd=0x${cmd.toString(16)} :: $hex")
                        }
                        val raw = buf.copyOf(len)
                        when (val parsed = parser.parse(raw)) {
                            is PowerAReportParser.Result.State -> {
                                onReport(parsed.state, raw)
                            }
                            is PowerAReportParser.Result.GuideAck -> {
                                PowerAProtocol.sendGuideAck(connection, endpointOut, parsed.seq)
                                onReport(parsed.state, raw)
                            }
                            PowerAReportParser.Result.NeedsInit -> {
                                Log.i(TAG, "GIP announce received, sending power-on")
                                PowerAProtocol.sendInit(connection, endpointOut)
                            }
                            PowerAReportParser.Result.Ignored -> Unit
                        }
                    }
                    len == 0 -> yield()
                    else -> yield()
                }
            }
            Log.i(TAG, "PowerA read loop stopped after $totalReports reports")
        }
    }

    fun stop() {
        job?.cancel()
        job = null
    }
}
