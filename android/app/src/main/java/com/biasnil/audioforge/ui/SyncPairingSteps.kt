package com.biasnil.audioforge.ui

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.net.Uri
import android.provider.Settings
import android.util.Size
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.Preview
import androidx.camera.core.resolutionselector.ResolutionSelector
import androidx.camera.core.resolutionselector.ResolutionStrategy
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.lifecycle.awaitInstance
import androidx.camera.view.PreviewView
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.biasnil.audioforge.R
import com.biasnil.audioforge.sync.PairState
import com.google.zxing.WriterException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.util.concurrent.Executors

/** The other device needs a moment to read the screen, so it mustn't go dark. */
@Composable
private fun KeepScreenOn() {
    val view = LocalView.current
    DisposableEffect(view) {
        view.keepScreenOn = true
        onDispose { view.keepScreenOn = false }
    }
}

/** This phone's code: as a QR code, and in large letters to type. */
@Composable
internal fun CodeStep(showing: PairState.Showing?, clock: () -> Long, onCancel: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onCancel)
    KeepScreenOn()
    var left by remember(showing) { mutableIntStateOf(showing?.let { secondsLeft(it.endsAt, clock()) } ?: 0) }
    LaunchedEffect(showing) {
        val endsAt = showing?.endsAt ?: return@LaunchedEffect
        while (left > 0) {
            delay(((endsAt - clock() - 1).coerceAtLeast(0) % 1000) + 1) // when the number changes
            left = secondsLeft(endsAt, clock())
        }
    }
    StepColumn(modifier, center = true) {
        StepText(stringResource(R.string.sync_code_note))
        // An ended code is taken away: nobody should start typing it.
        if (showing == null || left == 0) {
            CircularProgressIndicator()
            StepText(stringResource(R.string.sync_code_new))
        } else {
            QrImage(showing.qr)
            StepText(stringResource(R.string.sync_code_or_type))
            Text(
                showing.code,
                // Its two halves keep their places in Arabic and Hebrew too; it breaks at the "-" if it's too wide.
                style = MaterialTheme.typography.displaySmall.copy(textDirection = TextDirection.Ltr),
                fontFamily = FontFamily.Monospace,
                fontWeight = FontWeight.Bold,
                textAlign = TextAlign.Center,
                // Read out letter by letter.
                modifier = Modifier.semantics { contentDescription = showing.code.filter { it != '-' }.toList().joinToString(" ") },
            )
            StepText(pluralStringResource(R.plurals.sync_code_seconds, left, left))
        }
        TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) }
    }
}

/** Black on white whatever the theme is: many scanners don't read it the other way round. */
@Composable
private fun QrImage(text: String) {
    val image by produceState<ImageBitmap?>(null, text) {
        value = withContext(Dispatchers.Default) {
            try {
                qrBitmap(text)
            } catch (e: WriterException) {
                null // the typed code is still there
            }
        }
    }
    BoxWithConstraints(Modifier.fillMaxWidth(), contentAlignment = Alignment.Center) {
        val side = min(maxWidth, 300.dp)
        Box(
            Modifier
                .size(side)
                .clip(RoundedCornerShape(12.dp))
                .background(Color.White),
        ) {
            image?.let {
                Image(
                    it,
                    contentDescription = stringResource(R.string.sync_code_qr),
                    contentScale = ContentScale.FillBounds,
                    filterQuality = FilterQuality.None, // sharp edges
                    modifier = Modifier.fillMaxSize(),
                )
            }
        }
    }
}

private fun qrBitmap(text: String): ImageBitmap {
    val matrix = qrMatrix(text)
    val pixels = IntArray(matrix.width * matrix.height) { i ->
        if (matrix.get(i % matrix.width, i / matrix.width)) android.graphics.Color.BLACK else android.graphics.Color.WHITE
    }
    return Bitmap.createBitmap(pixels, matrix.width, matrix.height, Bitmap.Config.ARGB_8888).asImageBitmap()
}

@Composable
internal fun TypeStep(onConnect: (String) -> Boolean, onCancel: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onCancel)
    var typed by rememberSaveable { mutableStateOf("") }
    var bad by rememberSaveable { mutableStateOf(false) }
    fun connect() {
        bad = !onConnect(typed)
    }
    StepColumn(modifier) {
        StepTitle(stringResource(R.string.sync_type))
        StepText(stringResource(R.string.sync_type_note))
        OutlinedTextField(
            value = typed,
            onValueChange = {
                typed = it.take(20)
                bad = false
            },
            label = { Text(stringResource(R.string.sync_type_label)) },
            isError = bad,
            supportingText = if (bad) ({
                Text(stringResource(R.string.sync_type_bad), Modifier.semantics { liveRegion = LiveRegionMode.Polite })
            }) else null,
            singleLine = true,
            textStyle = MaterialTheme.typography.headlineSmall.copy(fontFamily = FontFamily.Monospace, textDirection = TextDirection.Ltr),
            keyboardOptions = KeyboardOptions(
                capitalization = KeyboardCapitalization.Characters,
                autoCorrectEnabled = false,
                keyboardType = KeyboardType.Ascii,
                imeAction = ImeAction.Go,
            ),
            keyboardActions = KeyboardActions(onGo = { connect() }),
            modifier = Modifier.fillMaxWidth(),
        )
        MainButton(stringResource(R.string.sync_connect), ::connect, enabled = typed.isNotBlank())
        TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) }
    }
}

/** Asks for the camera, then looks for the PC's code with it. Typing always works instead. */
@Composable
internal fun ScanStep(onScanned: (String) -> Unit, onType: () -> Unit, onCancel: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onCancel)
    val context = LocalContext.current
    fun granted() = ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
    /** Null until the user has answered. */
    var access by rememberSaveable { mutableStateOf(if (granted()) CameraAccess.Granted else null) }
    var asked by rememberSaveable { mutableStateOf(false) }
    var broken by rememberSaveable { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        val again = context.findActivity()?.let { ActivityCompat.shouldShowRequestPermissionRationale(it, Manifest.permission.CAMERA) } == true
        access = cameraAccess(ok, again)
    }
    LaunchedEffect(Unit) {
        if (access == null && !asked) {
            asked = true // turning the phone doesn't ask a second time
            ask.launch(Manifest.permission.CAMERA)
        }
    }
    // Allowed (or taken away) in the phone's settings meanwhile.
    LifecycleResumeEffect(Unit) {
        if (granted()) access = CameraAccess.Granted else if (access == CameraAccess.Granted) access = CameraAccess.Refused
        onPauseOrDispose {}
    }

    StepColumn(modifier, center = true) {
        when {
            broken -> StepText(stringResource(R.string.sync_camera_failed))
            access == CameraAccess.Granted -> {
                StepText(stringResource(R.string.sync_scan_hint))
                QrScanner(onFound = onScanned, onFailed = { broken = true })
            }
            access == CameraAccess.Refused -> {
                StepText(stringResource(R.string.sync_camera_why))
                MainButton(stringResource(R.string.sync_camera_allow), { ask.launch(Manifest.permission.CAMERA) })
            }
            access == CameraAccess.Blocked -> {
                StepText(stringResource(R.string.sync_camera_blocked))
                MainButton(stringResource(R.string.sync_camera_settings), {
                    openScreen(context, Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", context.packageName, null)))
                })
            }
            else -> StepText(stringResource(R.string.sync_camera_why))
        }
        OtherButton(stringResource(R.string.sync_type), onType)
        TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) }
    }
}

/** The camera picture, until there's a QR code in it. [onFound] gets the first one, once. */
@Composable
private fun QrScanner(onFound: (String) -> Unit, onFailed: () -> Unit) {
    KeepScreenOn()
    val context = LocalContext.current
    val owner = LocalLifecycleOwner.current
    val found by rememberUpdatedState(onFound)
    val failed by rememberUpdatedState(onFailed)
    // A TextureView: a SurfaceView would show through rounded corners and dialogs.
    val preview = remember { PreviewView(context).apply { implementationMode = PreviewView.ImplementationMode.COMPATIBLE } }
    LaunchedEffect(owner) {
        val text = try {
            scanQr(context, preview) { provider, selector, picture, analysis -> provider.bindToLifecycle(owner, selector, picture, analysis) }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            null // no camera, or another app has it
        }
        if (text != null) found(text) else failed()
    }
    val description = stringResource(R.string.sync_scan_hint)
    AndroidView(
        factory = { preview },
        modifier = Modifier
            .widthIn(max = 360.dp)
            .fillMaxWidth()
            .aspectRatio(1f)
            .clip(RoundedCornerShape(16.dp))
            .semantics { contentDescription = description },
    )
}

private suspend fun scanQr(
    context: Context,
    view: PreviewView,
    bind: (ProcessCameraProvider, CameraSelector, Preview, ImageAnalysis) -> Unit,
): String? {
    val provider = ProcessCameraProvider.awaitInstance(context)
    val selector = listOf(CameraSelector.DEFAULT_BACK_CAMERA, CameraSelector.DEFAULT_FRONT_CAMERA).firstOrNull(provider::hasCamera) ?: return null
    val picture = Preview.Builder().build().apply { surfaceProvider = view.surfaceProvider }
    // The 640 x 480 CameraX takes by itself is too coarse for a code this long at arm's length.
    val analysis = ImageAnalysis.Builder()
        .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
        .setResolutionSelector(
            ResolutionSelector.Builder()
                .setResolutionStrategy(ResolutionStrategy(Size(1280, 720), ResolutionStrategy.FALLBACK_RULE_CLOSEST_LOWER_THEN_HIGHER))
                .build()
        )
        .build()
    val text = CompletableDeferred<String>()
    val reader = Executors.newSingleThreadExecutor()
    try {
        var brightness = ByteArray(0)
        analysis.setAnalyzer(reader) { image ->
            image.use {
                if (text.isCompleted) return@use
                val plane = it.planes[0]
                val size = plane.rowStride * it.height
                if (brightness.size != size) brightness = ByteArray(size)
                // The last line may come without its padding.
                plane.buffer.run { rewind(); get(brightness, 0, minOf(remaining(), size)) }
                readQr(brightness, plane.rowStride, it.width, it.height)?.let(text::complete)
            }
        }
        bind(provider, selector, picture, analysis)
        return text.await()
    } finally {
        analysis.clearAnalyzer()
        provider.unbind(picture, analysis)
        reader.shutdown()
    }
}
