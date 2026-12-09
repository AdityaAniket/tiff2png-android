package com.example.tiff2png

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.IBinder
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import java.util.Locale

object Native {
  init { System.loadLibrary("tiff2png") }
  external fun convert(inFd: Int, outFd: Int): String
}

object ConversionState {
  val lines = mutableListOf<String>()
  @Volatile var busy = false
  @Volatile var currentIndex = 0
  @Volatile var totalCount = 0
  @Volatile var listener: (() -> Unit)? = null

  fun say(s: String) {
    synchronized(lines) {
      lines.add(s)
      if (lines.size > 80) lines.removeAt(0)
    }
    listener?.invoke()
  }

  fun notifyChanged() {
    listener?.invoke()
  }
}

class ConvertService : Service() {
  companion object {
    const val ACTION_START = "com.example.tiff2png.START"
    const val EXTRA_URIS = "uris"
    const val EXTRA_TREE = "tree"
    private const val CHANNEL_ID = "tiff2png_bg"
    private const val NOTIF_ID = 1001
  }

  private val nm by lazy { getSystemService(NOTIFICATION_SERVICE) as NotificationManager }

  override fun onBind(intent: Intent?): IBinder? = null

  override fun onCreate() {
    super.onCreate()
    val ch = NotificationChannel(CHANNEL_ID, "Conversion", NotificationManager.IMPORTANCE_LOW)
    nm.createNotificationChannel(ch)
  }

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    if (intent?.action != ACTION_START) {
      stopSelf()
      return START_NOT_STICKY
    }
    if (ConversionState.busy) {
      ConversionState.say("BUSY // BATCH ALREADY RUNNING")
      return START_NOT_STICKY
    }
    val uris: ArrayList<Uri> = if (Build.VERSION.SDK_INT >= 33) {
      intent.getParcelableArrayListExtra(EXTRA_URIS, Uri::class.java) ?: arrayListOf()
    } else {
      @Suppress("DEPRECATION")
      intent.getParcelableArrayListExtra(EXTRA_URIS) ?: arrayListOf()
    }
    val tree: Uri? = if (Build.VERSION.SDK_INT >= 33) {
      intent.getParcelableExtra(EXTRA_TREE, Uri::class.java)
    } else {
      @Suppress("DEPRECATION")
      intent.getParcelableExtra(EXTRA_TREE)
    }
    if (uris.isEmpty() || tree == null) {
      stopSelf()
      return START_NOT_STICKY
    }

    ConversionState.busy = true
    ConversionState.currentIndex = 0
    ConversionState.totalCount = uris.size
    ConversionState.notifyChanged()

    startForeground(NOTIF_ID, buildNotif("CONVERTING 0/${uris.size}", 0, uris.size))
    Thread { runBatch(uris, tree) }.start()
    return START_NOT_STICKY
  }

  private fun buildNotif(text: String, done: Int, total: Int): Notification {
    val openPi = PendingIntent.getActivity(
      this, 0, Intent(this, MainActivity::class.java),
      PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
    )
    return Notification.Builder(this, CHANNEL_ID)
      .setSmallIcon(android.R.drawable.stat_sys_download)
      .setContentTitle("TIFF // PNG16")
      .setContentText(text)
      .setProgress(total, done, total <= 0)
      .setOngoing(true)
      .setOnlyAlertOnce(true)
      .setContentIntent(openPi)
      .build()
  }

  private fun listExistingPngs(tree: Uri): Set<String> {
    val set = hashSetOf<String>()
    try {
      val childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
      contentResolver.query(
        childrenUri,
        arrayOf(DocumentsContract.Document.COLUMN_DISPLAY_NAME),
        null, null, null
      )?.use { c ->
        val nameCol = c.getColumnIndexOrThrow(DocumentsContract.Document.COLUMN_DISPLAY_NAME)
        while (c.moveToNext()) {
          val name = c.getString(nameCol) ?: continue
          if (name.endsWith(".png", ignoreCase = true)) set.add(name.lowercase())
        }
      }
    } catch (_: Throwable) { }
    return set
  }

  private fun runBatch(uris: List<Uri>, tree: Uri) {
    var ok = 0; var skipped = 0; var bad = 0
    val existing = listExistingPngs(tree)
    val dir = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))

    uris.forEachIndexed { idx, u ->
      ConversionState.currentIndex = idx + 1
      nm.notify(NOTIF_ID, buildNotif("CONVERTING ${idx + 1}/${uris.size}", idx, uris.size))
      ConversionState.notifyChanged()

      val name = contentResolver.query(u, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
        ?.use { if (it.moveToFirst()) it.getString(0) else null } ?: "IMG_${idx + 1}.TIF"
      val base = name.replace(Regex("\\.tiff?$", RegexOption.IGNORE_CASE), "")
      val targetName = "$base.png"

      if (existing.contains(targetName.lowercase())) {
        ConversionState.say(String.format(Locale.US, "[%02d/%02d] SKIP  %s", idx + 1, uris.size, targetName))
        skipped++
        return@forEachIndexed
      }

      ConversionState.say(String.format(Locale.US, "[%02d/%02d] PROC  %s", idx + 1, uris.size, name))
      val t0 = System.currentTimeMillis()
      var outDoc: Uri? = null

      try {
        outDoc = DocumentsContract.createDocument(contentResolver, dir, "image/png", targetName)
          ?: throw Exception("CREATE_FAILED")
        var info = ""
        contentResolver.openFileDescriptor(u, "r")!!.use { inPfd ->
          contentResolver.openFileDescriptor(outDoc, "wt")!!.use { outPfd ->
            info = Native.convert(inPfd.fd, outPfd.fd)
          }
        }
        val sec = String.format(Locale.US, "%.2fs", (System.currentTimeMillis() - t0) / 1000.0)
        ConversionState.say("  OK   $targetName  [$info]  $sec")

        val deleted = try { DocumentsContract.deleteDocument(contentResolver, u) } catch (_: Throwable) { false }
        if (deleted) ConversionState.say("  DEL  $name")
        ok++
      } catch (e: Throwable) {
        outDoc?.let { try { DocumentsContract.deleteDocument(contentResolver, it) } catch (_: Throwable) { } }
        ConversionState.say("  ERR  $name : ${e.message}")
        bad++
      }
    }

    val summary = "DONE // $ok OK" + (if (skipped > 0) "  $skipped SKIP" else "") + (if (bad > 0) "  $bad ERR" else "")
    ConversionState.say(summary)
    ConversionState.busy = false
    ConversionState.notifyChanged()
    stopForeground(STOP_FOREGROUND_REMOVE)
    stopSelf()
  }
}
