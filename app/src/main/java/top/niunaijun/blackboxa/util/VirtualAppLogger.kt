package top.niunaijun.blackboxa.util

import android.content.Context
import android.util.Log
import top.niunaijun.blackboxa.util.LogFileHelper
import java.io.BufferedReader
import java.io.InputStreamReader
import java.util.concurrent.ConcurrentHashMap
import kotlin.concurrent.thread

object VirtualAppLogger {
    private const val TAG = "VirtualAppLogger"

    private val jobs = ConcurrentHashMap<String, LogJob>()

    fun startLogging(context: Context, packageName: String?, processName: String?) {
        val key = (packageName ?: "unknown") + "@" + (processName ?: "unknown")
        if (jobs.containsKey(key)) return
        val appCtx = try {
            context.applicationContext ?: context
        } catch (e: Exception) {
            context
        }
        val job = LogJob(appCtx, packageName, processName)
        jobs[key] = job
        job.start()
        Log.d(TAG, "startLogging for $key")
    }

    fun stopLogging(packageName: String?, processName: String?) {
        val key = (packageName ?: "unknown") + "@" + (processName ?: "unknown")
        val job = jobs.remove(key)
        job?.stop()
        Log.d(TAG, "stopLogging for $key")
    }

    private class LogJob(private val context: Context, private val packageName: String?, private val processName: String?) {
        @Volatile
        private var running = false
        private var process: java.lang.Process? = null

        fun start() {
            running = true
            thread(start = true, isDaemon = true, name = "VirtualAppLogger-${packageName}") {
                    try {
                        val pb = ProcessBuilder("logcat", "-v", "time")
                        pb.redirectErrorStream(true)
                        process = pb.start()
                        val reader = BufferedReader(InputStreamReader(process!!.inputStream))
                        var line: String? = null
                        while (running) {
                            val l = reader.readLine() ?: break
                            line = l
                            if (matches(l)) {
                                try {
                                    // Log.i(TAG, "Logging line for $packageName/$processName: $l")
                                    LogFileHelper.writeLog(context, packageName, android.os.Process.myPid(), l)
                                } catch (e: Exception) {
                                    Log.e(TAG, "Failed to write log line", e)
                                }
                            }
                        }
                        try {
                            reader.close()
                        } catch (e: Exception) {
                            // ignore
                        }
                } catch (e: Exception) {
                    Log.e(TAG, "LogJob encountered error", e)
                } finally {
                    stopProcess()
                }
            }
        }

        private fun matches(line: String): Boolean {
            if (!packageName.isNullOrEmpty() && line.contains(packageName)) return true
            if (!processName.isNullOrEmpty() && line.contains(processName)) return true
            return false
        }

        fun stop() {
            running = false
            stopProcess()
        }

        private fun stopProcess() {
            try {
                process?.destroy()
            } catch (e: Exception) {
                Log.e(TAG, "Failed to destroy logcat process", e)
            } finally {
                process = null
            }
        }
    }
}
