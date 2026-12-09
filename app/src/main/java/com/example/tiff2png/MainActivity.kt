package com.example.tiff2png

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.graphics.drawable.StateListDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowInsets
import android.widget.*
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts

class MainActivity : ComponentActivity() {
  private var tree: Uri? = null
  private val pendingUris = arrayListOf<Uri>()

  private lateinit var folderLabel: TextView
  private lateinit var btnOutputFolder: Button
  private lateinit var btnChooseTiff: Button
  private lateinit var btnWholeFolder: Button
  private lateinit var progress: ProgressBar
  private lateinit var scroll: ScrollView
  private lateinit var log: TextView

  private val prefs by lazy { getSharedPreferences("settings", MODE_PRIVATE) }
  private val askNotifPerm = registerForActivityResult(ActivityResultContracts.RequestPermission()) { }

  // Mechanical typewriter + fade state
  private val uiHandler = Handler(Looper.getMainLooper())
  private val displayedLines = mutableListOf<String>()
  private var queuedCount = 0
  private var typingLine: String? = null
  private var typingCharIdx = 0
  private val typeRunnable = object : Runnable {
    override fun run() {
      val cur = typingLine
      if (cur == null) {
        val nextLine = synchronized(ConversionState.lines) {
          if (queuedCount < ConversionState.lines.size) ConversionState.lines[queuedCount++] else null
        }
        if (nextLine != null) {
          typingLine = nextLine
          typingCharIdx = 0
          uiHandler.post(this)
        }
        return
      }
      if (typingCharIdx < cur.length) {
        typingCharIdx = (typingCharIdx + 2).coerceAtMost(cur.length)
        renderLog()
        uiHandler.postDelayed(this, 12L)
      } else {
        displayedLines.add(cur)
        if (displayedLines.size > 40) displayedLines.removeAt(0)
        typingLine = null
        typingCharIdx = 0
        renderLog()
        uiHandler.postDelayed(this, 20L)
      }
    }
  }

  private val pickTree = registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { u ->
    if (u != null) {
      persistTreePermission(u)
      prefs.edit().putString("tree", u.toString()).commit()
      setTree(u)
      ConversionState.say("OUT // FOLDER SAVED")
      if (pendingUris.isNotEmpty() && !ConversionState.busy) {
        val queued = ArrayList(pendingUris)
        pendingUris.clear()
        startBatch(queued)
      }
    }
  }

  private val pickTiffs = registerForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { l ->
    if (l.isNotEmpty()) startBatch(ArrayList(l))
  }

  private val pickInputTree = registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { u ->
    if (u != null) {
      val tiffs = scanFolderForTiffs(u)
      if (tiffs.isEmpty()) ConversionState.say("EMPTY // NO TIFF FILES IN FOLDER")
      else startBatch(tiffs)
    }
  }

  private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

  // Tactile 90s hardware keycap drawable: raised bevel normal, depressed flat on press
  private fun keycapDrawable(faceColor: Int, borderColor: Int, shadowColor: Int): StateListDrawable {
    val r = dp(6).toFloat()
    val bevel = dp(3)

    val shadow = GradientDrawable().apply {
      shape = GradientDrawable.RECTANGLE; cornerRadius = r; setColor(shadowColor)
    }
    val faceNormal = GradientDrawable().apply {
      shape = GradientDrawable.RECTANGLE; cornerRadius = r
      setColor(faceColor); setStroke(dp(1), borderColor)
    }
    val normalLayer = LayerDrawable(arrayOf(shadow, faceNormal)).apply {
      setLayerInset(0, 0, bevel, 0, 0)
      setLayerInset(1, 0, 0, 0, bevel)
    }

    val facePressed = GradientDrawable().apply {
      shape = GradientDrawable.RECTANGLE; cornerRadius = r
      setColor(faceColor); setStroke(dp(1), borderColor)
    }
    val pressedLayer = LayerDrawable(arrayOf(facePressed)).apply {
      setLayerInset(0, 0, bevel, 0, 0)
    }

    return StateListDrawable().apply {
      addState(intArrayOf(android.R.attr.state_pressed), pressedLayer)
      addState(intArrayOf(), normalLayer)
    }
  }

  private fun makeTactileButton(label: String, primary: Boolean): Button {
    val face = if (primary) 0xFFEAEAEA.toInt() else 0xFF121212.toInt()
    val text = if (primary) 0xFF000000.toInt() else 0xFFE5E5E5.toInt()
    val border = if (primary) 0xFFFFFFFF.toInt() else 0xFF3A3A3A.toInt()
    val shadow = if (primary) 0xFF737373.toInt() else 0xFF262626.toInt()

    return Button(this).apply {
      this.text = label
      isAllCaps = true
      typeface = Typeface.MONOSPACE
      textSize = 13f
      letterSpacing = 0.10f
      setTextColor(text)
      background = keycapDrawable(face, border, shadow)
      stateListAnimator = null
      setPadding(dp(14), dp(13), dp(14), dp(15))
      setOnTouchListener { v, ev ->
        when (ev.action) {
          MotionEvent.ACTION_DOWN -> v.translationY = dp(2).toFloat()
          MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> v.translationY = 0f
        }
        false
      }
    }
  }

  override fun onCreate(b: Bundle?) {
    super.onCreate(b)
    if (Build.VERSION.SDK_INT >= 30) window.setDecorFitsSystemWindows(false)

    val pad = dp(18)
    val root = LinearLayout(this).apply {
      orientation = LinearLayout.VERTICAL
      setBackgroundColor(Color.BLACK)
      setPadding(pad, pad, pad, pad)
      setOnApplyWindowInsetsListener { v, insets ->
        val (top, bottom, left, right) = if (Build.VERSION.SDK_INT >= 30) {
          val sys = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
          intArrayOf(sys.top, sys.bottom, sys.left, sys.right)
        } else {
          @Suppress("DEPRECATION")
          intArrayOf(insets.systemWindowInsetTop, insets.systemWindowInsetBottom, insets.systemWindowInsetLeft, insets.systemWindowInsetRight)
        }
        v.setPadding(pad + left, pad + top, pad + right, pad + bottom)
        insets
      }
    }

    // Minimalist 90s camera / Nothing header
    val header = LinearLayout(this).apply {
      orientation = LinearLayout.HORIZONTAL
      gravity = Gravity.CENTER_VERTICAL
      setPadding(0, dp(4), 0, dp(10))
    }
    val title = TextView(this).apply {
      text = "TIFF // PNG16"
      textSize = 18f
      typeface = Typeface.MONOSPACE
      letterSpacing = 0.08f
      setTextColor(0xFFFFFFFF.toInt())
    }
    val spec = TextView(this).apply {
      text = "48B P3 LOSSLESS"
      textSize = 10.5f
      typeface = Typeface.MONOSPACE
      letterSpacing = 0.10f
      setTextColor(0xFFA3A3A3.toInt())
      background = GradientDrawable().apply {
        shape = GradientDrawable.RECTANGLE
        cornerRadius = dp(3).toFloat()
        setColor(0xFF0A0A0A.toInt())
        setStroke(dp(1), 0xFF333333.toInt())
      }
      setPadding(dp(8), dp(3), dp(8), dp(3))
    }
    header.addView(title, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
    header.addView(spec)

    // Hairline divider
    fun divider(): View = View(this).apply {
      setBackgroundColor(0xFF222222.toInt())
    }

    folderLabel = TextView(this).apply {
      textSize = 12f
      typeface = Typeface.MONOSPACE
      letterSpacing = 0.04f
      setTextColor(0xFF8C8C8C.toInt())
      setPadding(0, dp(10), 0, dp(14))
    }

    // Only 3 tactile hardware buttons
    btnOutputFolder = makeTactileButton("OUTPUT FOLDER", primary = false).apply {
      setOnClickListener { pickTree.launch(tree) }
    }
    btnChooseTiff = makeTactileButton("CHOOSE TIFF", primary = true).apply {
      setOnClickListener { pickTiffs.launch(arrayOf("image/tiff", "image/x-tiff", "image/*", "application/octet-stream")) }
    }
    btnWholeFolder = makeTactileButton("WHOLE FOLDER", primary = false).apply {
      setOnClickListener { pickInputTree.launch(null) }
    }

    progress = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply {
      isIndeterminate = false
      progressTintList = ColorStateList.valueOf(0xFFFFFFFF.toInt())
      progressBackgroundTintList = ColorStateList.valueOf(0xFF1F1F1F.toInt())
    }

    log = TextView(this).apply {
      typeface = Typeface.MONOSPACE
      textSize = 12f
      setLineSpacing(dp(4).toFloat(), 1f)
      setTextColor(0xFFD4D4D4.toInt())
    }
    scroll = ScrollView(this).apply {
      isVerticalFadingEdgeEnabled = true
      setFadingEdgeLength(dp(44))
      setPadding(0, dp(6), 0, dp(4))
      addView(log)
    }

    val lpBtn = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
      bottomMargin = dp(10)
    }
    val lpDiv = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(1))

    root.addView(header)
    root.addView(divider(), lpDiv)
    root.addView(folderLabel)
    root.addView(btnOutputFolder, lpBtn)
    root.addView(btnChooseTiff, lpBtn)
    root.addView(btnWholeFolder, lpBtn)
    root.addView(progress, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(6)).apply {
      topMargin = dp(4); bottomMargin = dp(8)
    })
    root.addView(divider(), lpDiv)
    root.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
    setContentView(root)

    // Pre-load any existing history
    synchronized(ConversionState.lines) {
      displayedLines.addAll(ConversionState.lines.takeLast(40))
      queuedCount = ConversionState.lines.size
    }
    renderLog()

    restoreSavedTree()

    if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
      askNotifPerm.launch(Manifest.permission.POST_NOTIFICATIONS)
    }

    ConversionState.listener = { runOnUiThread { syncUi() } }
    syncUi()
    handleIncomingIntent(intent)
  }

  private fun renderLog() {
    val ssb = SpannableStringBuilder()
    val total = displayedLines.size
    for (i in 0 until total) {
      val age = total - 1 - i + (if (typingLine != null) 1 else 0)
      val lum = when {
        age <= 1 -> 0xFFF0F0F0.toInt()
        age <= 3 -> 0xFFB0B0B0.toInt()
        age <= 6 -> 0xFF737373.toInt()
        age <= 10 -> 0xFF454545.toInt()
        else -> 0xFF262626.toInt()
      }
      val start = ssb.length
      ssb.append(displayedLines[i]).append('\n')
      ssb.setSpan(ForegroundColorSpan(lum), start, ssb.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
    }
    typingLine?.let { cur ->
      val start = ssb.length
      ssb.append(cur.substring(0, typingCharIdx))
      if (typingCharIdx < cur.length) ssb.append('_')
      ssb.setSpan(ForegroundColorSpan(0xFFFFFFFF.toInt()), start, ssb.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
    }
    log.text = ssb
    scroll.post { scroll.fullScroll(View.FOCUS_DOWN) }
  }

  private fun persistTreePermission(u: Uri) {
    val flagsList = listOf(
      Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION,
      Intent.FLAG_GRANT_WRITE_URI_PERMISSION,
      Intent.FLAG_GRANT_READ_URI_PERMISSION
    )
    for (flags in flagsList) {
      try { contentResolver.takePersistableUriPermission(u, flags); return } catch (_: SecurityException) { }
    }
  }

  private fun restoreSavedTree() {
    val savedStr = prefs.getString("tree", null)
    val saved = savedStr?.let { Uri.parse(it) }
    if (saved == null) { setTree(null); return }
    val hasPersisted = contentResolver.persistedUriPermissions.any {
      (it.uri == saved || it.uri.toString() == savedStr) && it.isWritePermission
    }
    val canQuery = if (hasPersisted) true else try {
      val docUri = DocumentsContract.buildDocumentUriUsingTree(saved, DocumentsContract.getTreeDocumentId(saved))
      contentResolver.query(docUri, arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID), null, null, null)
        ?.use { it.moveToFirst() } ?: false
    } catch (_: Throwable) { false }
    if (canQuery) setTree(saved) else setTree(null)
  }

  private fun scanFolderForTiffs(folderTree: Uri): ArrayList<Uri> {
    val out = arrayListOf<Uri>()
    try {
      val children = DocumentsContract.buildChildDocumentsUriUsingTree(folderTree, DocumentsContract.getTreeDocumentId(folderTree))
      contentResolver.query(
        children,
        arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME),
        null, null, null
      )?.use { c ->
        val idCol = c.getColumnIndexOrThrow(DocumentsContract.Document.COLUMN_DOCUMENT_ID)
        val nameCol = c.getColumnIndexOrThrow(DocumentsContract.Document.COLUMN_DISPLAY_NAME)
        while (c.moveToNext()) {
          val id = c.getString(idCol) ?: continue
          val name = c.getString(nameCol) ?: continue
          if (name.endsWith(".tif", true) || name.endsWith(".tiff", true)) {
            out.add(DocumentsContract.buildDocumentUriUsingTree(folderTree, id))
          }
        }
      }
    } catch (e: Throwable) {
      ConversionState.say("ERR // ${e.message}")
    }
    return out
  }

  override fun onNewIntent(intent: Intent) {
    super.onNewIntent(intent)
    setIntent(intent)
    handleIncomingIntent(intent)
  }

  override fun onDestroy() {
    ConversionState.listener = null
    uiHandler.removeCallbacksAndMessages(null)
    super.onDestroy()
  }

  private fun setTree(u: Uri?) {
    tree = u
    folderLabel.text = if (u == null) "OUT // NOT SET" else {
      val p = u.lastPathSegment ?: ""
      "OUT // " + p.substringAfter(':', p).ifEmpty { "INTERNAL" }.uppercase()
    }
    syncUi()
  }

  private fun syncUi() {
    val busy = ConversionState.busy
    btnOutputFolder.isEnabled = !busy
    btnOutputFolder.alpha = if (!busy) 1f else 0.35f
    btnChooseTiff.isEnabled = tree != null && !busy
    btnChooseTiff.alpha = if (btnChooseTiff.isEnabled) 1f else 0.35f
    btnWholeFolder.isEnabled = tree != null && !busy
    btnWholeFolder.alpha = if (btnWholeFolder.isEnabled) 1f else 0.35f

    progress.visibility = if (busy) View.VISIBLE else View.INVISIBLE
    if (busy && ConversionState.totalCount > 0) {
      progress.max = ConversionState.totalCount
      progress.progress = ConversionState.currentIndex
    }

    val hasNew = synchronized(ConversionState.lines) { queuedCount < ConversionState.lines.size }
    if (hasNew && typingLine == null) {
      uiHandler.removeCallbacks(typeRunnable)
      uiHandler.post(typeRunnable)
    }
  }

  private fun startBatch(uris: ArrayList<Uri>) {
    val t = tree ?: return
    if (ConversionState.busy) return
    val i = Intent(this, ConvertService::class.java).apply {
      action = ConvertService.ACTION_START
      putParcelableArrayListExtra(ConvertService.EXTRA_URIS, uris)
      putExtra(ConvertService.EXTRA_TREE, t)
    }
    startForegroundService(i)
  }

  private fun handleIncomingIntent(i: Intent?) {
    if (i == null) return
    val uris = arrayListOf<Uri>()
    when (i.action) {
      Intent.ACTION_VIEW -> i.data?.let { uris.add(it) }
      Intent.ACTION_SEND -> {
        val u: Uri? = if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
        else @Suppress("DEPRECATION") i.getParcelableExtra(Intent.EXTRA_STREAM)
        u?.let { uris.add(it) }
      }
      Intent.ACTION_SEND_MULTIPLE -> {
        val list: ArrayList<Uri>? = if (Build.VERSION.SDK_INT >= 33) i.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri::class.java)
        else @Suppress("DEPRECATION") i.getParcelableArrayListExtra(Intent.EXTRA_STREAM)
        if (list != null) uris.addAll(list)
      }
    }
    if (uris.isEmpty() && i.clipData != null) {
      val cd = i.clipData!!
      for (idx in 0 until cd.itemCount) cd.getItemAt(idx).uri?.let { uris.add(it) }
    }
    if (uris.isEmpty()) return

    if (tree != null && !ConversionState.busy) startBatch(uris)
    else if (tree == null) {
      pendingUris.clear()
      pendingUris.addAll(uris)
      ConversionState.say("IN  // ${uris.size} FILE(S) QUEUED. SET OUTPUT FOLDER.")
    }
  }
}
