package com.lvonasek.arcore3dscanner.ml;

import android.content.Context;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;
import android.util.Log;
import android.widget.Toast;

import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ui.AbstractActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.security.MessageDigest;

/**
 * The final model after a scan (rebuild), and the optional "Enhance with AI depth", off by default:
 * on-device AI depth that fills the gaps of ARCore's depth in that rebuild. With the setting off or
 * without a model no ML library is loaded; live scanning never uses it.
 *
 * Model files (ModelInfo.DEFAULT.file):
 *  - downloaded by the app (ModelDownloader): getFilesDir()/ml/, checked against the SHA-256;
 *  - placed by hand for testing: getExternalFilesDir(null)/ml/, i.e.
 *    adb push model.tflite /sdcard/Android/data/io.github.zoryc.parallax/files/ml/
 */
public final class AiDepth {

  private static final String TAG = "3DScanAI";
  private static volatile boolean sRunning = false;   // a rebuild with AI depth, so the native library is loaded

  private AiDepth() {}

  public static boolean isEnabled(Context context) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    return pref.getBoolean(context.getString(R.string.pref_ai_depth), false);
  }

  public static void setEnabled(Context context, boolean on) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    pref.edit().putBoolean(context.getString(R.string.pref_ai_depth), on).apply();
  }

  /** Where the app keeps the downloaded model. */
  public static File getDownloadedFile(Context context, ModelInfo model) {
    return new File(new File(context.getFilesDir(), "ml"), model.file);
  }

  /** Where a model placed with adb push is looked for (app-specific external storage). */
  public static File getManualFile(Context context, ModelInfo model) {
    File dir = context.getExternalFilesDir(null);
    return dir == null ? null : new File(new File(dir, "ml"), model.file);
  }

  /** The model file to use, or null: the downloaded one, else one placed by hand. */
  public static File findModel(Context context, ModelInfo model) {
    File downloaded = getDownloadedFile(context, model);
    if (downloaded.isFile() && downloaded.length() > 0)
      return downloaded;
    File manual = getManualFile(context, model);
    if ((manual != null) && manual.isFile() && manual.length() > 0)
      return manual;
    return null;
  }

  public static boolean isModelAvailable(Context context) {
    return findModel(context, ModelInfo.DEFAULT) != null;
  }

  /** Lower-case hex SHA-256 of a file, or "" on error. */
  public static String sha256(File file) {
    try (InputStream in = new FileInputStream(file)) {
      MessageDigest digest = MessageDigest.getInstance("SHA-256");
      byte[] buffer = new byte[1 << 16];
      int n;
      while ((n = in.read(buffer)) > 0)
        digest.update(buffer, 0, n);
      return toHex(digest.digest());
    } catch (Exception e) {
      Log.e(TAG, "sha256 " + file, e);
      return "";
    }
  }

  static String toHex(byte[] bytes) {
    StringBuilder sb = new StringBuilder();
    for (byte b : bytes)
      sb.append(String.format("%02x", b & 0xff));
    return sb.toString();
  }

  /**
   * The final model after a scan: replays the scan's dataset (the one given to
   * JNI.onARServiceConnected) through Parallax's own engine, with AI depth in the gaps if that is
   * on and a model is present, and writes it as the untextured OBJ `output`. On failure returns
   * false and leaves `output` as it was. Takes seconds, with AI depth minutes.
   */
  public static boolean rebuild(Context context, File output, double voxel, double maxDepth) {
    if (AbstractActivity.isDebugFailure("rebuild")) {
      Log.e(TAG, "debug.scanner.fail rebuild");
      return false;
    }
    ModelInfo model = ModelInfo.DEFAULT;
    File file = isEnabled(context) ? findModel(context, model) : null;
    if (file == null) {
      if (isEnabled(context))
        Log.i(TAG, "AI depth is on but no model file: " + getDownloadedFile(context, model) + " / " + getManualFile(context, model));
    } else if (!file.equals(getDownloadedFile(context, model))) {
      Log.i(TAG, "using the model placed by hand: " + file + " (sha256 " + sha256(file) + ")");
    }
    sRunning = file != null;
    boolean ok = nativeRebuild(output.getAbsolutePath(), voxel, maxDepth, file == null ? null : file.getAbsolutePath(),
            model.name, model.version, model.kind, model.width, model.height, model.promptWidth, model.promptHeight, model.fp16);
    sRunning = false;
    return ok;
  }

  /** Poisson reconstruction (postproc/poisson.cc) leaves <model>-before_poisson.ply and
   *  <model>-after_poisson.ply next to the model it rebuilt: deletes them. */
  public static void removePoissonIntermediate(File model) {
    if (model == null)
      return;
    for (String suffix : new String[] {"-before_poisson.ply", "-after_poisson.ply"}) {
      File f = new File(model.getPath() + suffix);
      if (f.exists() && !f.delete())
        Log.w(TAG, "could not delete " + f);
    }
  }

  /**
   * Back or Cancel pressed while the post-processing runs (FileManager): the rebuild goes on without
   * the AI depth. Returns true if there was AI depth to skip (the caller then does nothing else).
   * Call on the UI thread.
   */
  public static boolean cancelIfRunning(Context context) {
    if (!sRunning || !nativeSkip())
      return false;
    Log.i(TAG, "AI depth: skipped by the user");
    Toast.makeText(context, R.string.ai_depth_skipped, Toast.LENGTH_LONG).show();
    return true;
  }

  private static native boolean nativeRebuild(String output, double voxel, double maxDepth, String modelPath,
                                              String name, String version, int kind, int width, int height,
                                              int promptWidth, int promptHeight, boolean fp16);

  private static native boolean nativeSkip();
}
