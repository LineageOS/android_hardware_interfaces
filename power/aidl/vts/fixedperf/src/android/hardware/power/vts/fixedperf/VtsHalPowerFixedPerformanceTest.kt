/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package android.hardware.power.vts.fixedperf

import android.graphics.gpuprofiling.cts.TraceParser
import android.graphics.gpuprofiling.cts.TraceValidator
import android.graphics.gpuprofiling.cts.buildConfig
import com.android.tradefed.log.Log
import com.android.tradefed.log.LogUtil.CLog
import com.android.tradefed.result.FileInputStreamSource
import com.android.tradefed.result.LogDataType
import com.android.tradefed.testtype.DeviceJUnit4ClassRunner
import com.android.tradefed.testtype.DeviceJUnit4ClassRunner.TestLogData
import com.android.tradefed.testtype.junit4.BaseHostJUnit4Test
import com.android.tradefed.util.CommandStatus
import com.google.protobuf.CodedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.time.Duration
import org.hamcrest.CoreMatchers.`is`
import org.junit.After
import org.junit.Assert
import org.junit.Before
import org.junit.Ignore
import org.junit.Rule
import org.junit.Test
import org.junit.rules.ErrorCollector
import org.junit.rules.TestWatcher
import org.junit.runner.Description
import org.junit.runner.RunWith
import perfetto.protos.PerfettoConfig.TraceConfig
import perfetto.protos.PerfettoTrace.Trace

@RunWith(DeviceJUnit4ClassRunner::class)
class VtsHalPowerFixedPerformanceTest : BaseHostJUnit4Test() {

    private val traceFiles = mutableListOf<File>()

    @get:Rule val errorCollector = ErrorCollector()

    @get:Rule val testLogData = TestLogData()

    @get:Rule
    val testWatcher =
        object : TestWatcher() {
            override fun failed(e: Throwable, description: Description) {
                for (file in traceFiles) {
                    CLog.logAndDisplay(Log.LogLevel.INFO, "Trace files kept: ${file.name}")
                    testLogData.addTestLog(
                        file.name,
                        LogDataType.PERFETTO,
                        FileInputStreamSource(file),
                    )
                    file.delete()
                }
                CLog.logAndDisplay(
                    Log.LogLevel.ERROR,
                    "TEST FAILED; files saved: $traceFiles.",
                )
            }

            override fun succeeded(description: Description) {
                CLog.logAndDisplay(Log.LogLevel.INFO, "TEST SUCCEEDED; cleaning up trace files.")
                for (file in traceFiles) {
                    file.delete()
                }
            }
        }

    @After
    fun cleanup() {
        device.executeShellV2Command("/data/local/tmp/powerhalfixedperformancehelper false")
    }

    @Test
    @Ignore("b/503735038 - Test currently in development")
    fun testFixedPerformanceModeEnabled_frequenciesLimited() {
        val result =
            device.executeShellV2Command("/data/local/tmp/powerhalfixedperformancehelper true")
        errorCollector.checkThat(
            "Failed to set Fixed Performance mode: ${result.getStderr()}",
            result.getExitCode(),
            `is`(0),
        )

        val parsedTrace =
            TraceParser.parse(
                captureTrace(
                    buildConfig(
                        app = APP,
                        traceDuration = TRACE_DURATION,
                        counterIds = emptySet(),
                        counterPeriod = TRACE_COUNTER_PERIOD_1MS,
                        withRenderStages = false,
                        withGpuFrequency = true,
                        withCpuFrequency = true,
                    ),
                    "vts-trace-cpu-gpu-frequency",
                )
            )

        TraceValidator(errorCollector).validateGpuFrequencyRange(parsedTrace, 1.0)
        TraceValidator(errorCollector).validateCpuFrequencyRange(parsedTrace, 1.0)
    }

    fun restartTestApp() {
        val appStopStatus = device.executeShellV2Command("am force-stop $APP")
        Assert.assertEquals(CommandStatus.SUCCESS, appStopStatus.status)

        val activityStatus = device.executeShellV2Command("am start -n $ACTIVITY")
        Assert.assertEquals(CommandStatus.SUCCESS, activityStatus.status)
    }

    private fun captureTrace(traceConfig: TraceConfig, traceFileName: String): Trace {
        restartTestApp()

        val configFile = File.createTempFile("perfetto", ".cfg")
        val traceFilePath = "$TRACE_FILE_PREFIX$traceFileName"
        FileOutputStream(configFile).use { traceConfig.writeTo(it) }

        val queryStatus =
            device.executeShellV2Command("perfetto -c - -o $traceFilePath", configFile)
        Assert.assertEquals(CommandStatus.SUCCESS, queryStatus.status)

        val traceResult = device.pullFile(traceFilePath)
        Assert.assertNotNull("Failed to pull trace file from device: $traceFilePath", traceResult)
        val trace =
            FileInputStream(traceResult!!).use { Trace.parseFrom(CodedInputStream.newInstance(it)) }

        traceFiles.add(traceResult)
        configFile.delete()

        val deleteTraceStatus = device.executeShellV2Command("rm -f $traceFilePath")
        Assert.assertEquals(CommandStatus.SUCCESS, deleteTraceStatus.status)

        return trace
    }

    companion object {
        const val TAG = "VtsHalPowerFixedPerformanceTest"
        private const val TRACE_FILE_PREFIX = "/data/misc/perfetto-traces/"
        private const val APP = "android.hardware.power.vts.fixedperf.app"
        private const val APK = "VtsFixedPerformanceDataApp.apk"
        private const val ACTIVITY = "$APP/.FixedPerformanceNativeActivity"
        private val TRACE_COUNTER_PERIOD_1MS: Duration = Duration.ofMillis(1)
        private val TRACE_DURATION: Duration = Duration.ofSeconds(30)
    }
}
