package com.lvonasek.arcore3dscanner.ui;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.res.Resources;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Parcelable;
import android.preference.PreferenceManager;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;

import com.lvonasek.arcore3dscanner.BuildConfig;
import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.arcore3dscanner.main.JNI;
import com.lvonasek.arcore3dscanner.main.ScanStore;
import com.lvonasek.utils.Compass;
import com.lvonasek.utils.Compatibility;
import com.lvonasek.utils.IO;

import java.io.BufferedReader;
import java.io.File;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public abstract class AbstractActivity extends Activity {
  protected static final String DELETE_POSTFIX = ".#$%";
  protected static final String FILE_KEY = "FILE2OPEN";
  protected static final String TEMP_DIRECTORY = "dataset";
  protected static final String URL_KEY = "URL2OPEN";

  static final String NEW_MODEL_DIRECTORY = "/Parallax/";
  protected static final String RESULT_KEY = "result", RESULT_TEXT_KEY = "result_text";
  private static final int PERMISSIONS_CODE = 1987;
  public static final String TAG = "arcore_app";

  private Compass mCompass;
  protected Runnable onPermissionFail = null;
  protected Runnable onPermissionSuccess = null;
  private static final ArrayList<File> toDelete = new ArrayList<>();
  /** Application context, for the app-specific dataset directory (see getTempPath). */
  private static Context sAppContext;
  private static ScanStore sStore;
  private static String sDatasetMode;
  private static String sDebugFailures;

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);
    setAppContext(this);
    getDebugFailures();
  }

  public static void setAppContext(Context context) {
    if ((sAppContext == null) && (context != null))
      sAppContext = context.getApplicationContext();
  }

  public float convertDpToPx(float dp) {
    return dp * ((float) getResources().getDisplayMetrics().densityDpi / DisplayMetrics.DENSITY_DEFAULT);
  }

  public float convertPxToDp(float px) {
    return px / ((float) getResources().getDisplayMetrics().densityDpi / DisplayMetrics.DENSITY_DEFAULT);
  }

  public static void deleteOnBackground(File file) {
    synchronized (toDelete) {

      //add file into queue
      boolean start = toDelete.isEmpty();
      toDelete.add(file);

      //start background thread
      if (start) {
        new Thread(() -> {
          while (true) {

            //get next file
            File f;
            synchronized (toDelete) {
              if (toDelete.isEmpty()) {
                return;
              }
              f = toDelete.get(0);
              toDelete.remove(0);
            }

            //delete file
            IO.deleteRecursive(f);
          }
        }).start();
      }
    }
  }

  public static void deleteRecursive(File file) {
    for (int i = 0; i < 50; i++) {
      File finalFile = new File(file.getAbsolutePath() + DELETE_POSTFIX + i);
      if (file.renameTo(finalFile)) {
        deleteOnBackground(finalFile);
        return;
      }
    }
    IO.deleteRecursive(file);
  }

  public int getNavigationBarHeight() {
    Resources resources = getResources();
    int resourceId = resources.getIdentifier("navigation_bar_height", "dimen", "android");
    if (resourceId > 0) {
      return resources.getDimensionPixelSize(resourceId);
    }
    return 0;
  }

  public int getStatusBarHeight() {
    int result = 0;
    int resourceId = getResources().getIdentifier("status_bar_height", "dimen", "android");
    if (resourceId > 0) {
      result = getResources().getDimensionPixelSize(resourceId);
    }
    return result;
  }

  public abstract int getNavigationBarColor();

  public abstract int getStatusBarColor();

  public static int getBackend(Activity context)
  {
    return Compatibility.shouldUseHuawei(context) ? 1 : 0;
  }

  public static float getResolution(Context context)
  {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    String value = pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_resolution), "0.04");
    if (value.compareTo("0") == 0) value = "0.04";
    return Float.parseFloat(value);
  }

  public static boolean isCameraFeedOn(Context context) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    return pref.getBoolean(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_camera), false);
  }

  public static boolean isFaceModeOn(Context context)
  {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    return pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_mode), "realtime").compareTo("face") == 0;
  }

  public static boolean isProVersion(Context context) {
    return true;
  }

  public static boolean isPostProcessLaterOn(Context context) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    boolean later = pref.getBoolean(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_later), false);
    String mode = pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_mode), "realtime");
    return later || (mode.compareTo("dataset") == 0);
  }

  public static boolean isTofOn(Activity activity)
  {
    boolean supported = isTofSupported(activity);
    String key = activity.getString(com.lvonasek.arcore3dscanner.R.string.pref_depth);
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(activity);
    return pref.getBoolean(key, supported) && supported;
  }

  public static boolean isTofSupported(Activity activity)
  {
    switch (getBackend(activity)) {
      case 0:
        return Compatibility.isGoogleToFSupported(activity);
      case 1:
        return Compatibility.isHuaweiToFSupported(activity);
      default:
        return false;
    }
  }

  public static ArrayList<String> listFiles(File file) {
    ArrayList<String> output = new ArrayList<>();
    File[] files = file.listFiles();
    if (files != null) {
      for (File f : files) {
        if (!f.getAbsolutePath().contains(DELETE_POSTFIX)) {
          output.add(f.getAbsolutePath());
        } else {
          deleteOnBackground(f);
        }
      }
    }
    return output;
  }

  public static void openURL(Activity context, String url) {

    //get apps capable of opening URL
    Intent intent = new Intent(Intent.ACTION_VIEW);
    intent.setData(Uri.parse(url));
    List<Intent> targetedShareIntents = new ArrayList<>();
    for (ResolveInfo info : context.getPackageManager().queryIntentActivities(intent, 0)) {
      Intent targetedShare = new Intent(Intent.ACTION_VIEW);
      targetedShare.setData(Uri.parse(url));
      if (!info.activityInfo.packageName.equalsIgnoreCase(context.getPackageName())) {
        targetedShare.setPackage(info.activityInfo.packageName);
        targetedShareIntents.add(targetedShare);
      }
    }

    //show chooser
    if (!targetedShareIntents.isEmpty()) {
      Intent chooserIntent = Intent.createChooser(targetedShareIntents.remove(0), url);
      chooserIntent.putExtra(Intent.EXTRA_INITIAL_INTENTS, targetedShareIntents.toArray(new Parcelable[0]));
      context.startActivity(chooserIntent);
    }
  }

  public static void setOrientation(boolean portrait, Activity activity) {
    int value = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
    if (!portrait)
      value = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
    activity.setRequestedOrientation(value);
  }

  @Override
  protected void onPause() {
    mCompass.onPause();
    super.onPause();
  }

  @Override
  protected void onResume() {
    super.onResume();
    setWindow(getStatusBarColor(), getNavigationBarColor());
    setOrientation(true, this);

    mCompass = new Compass(this);
    mCompass.onResume();
  }

  public void setWindow(int statusBarColor, int navigationBarColor) {
    int lFlags = getWindow().getDecorView().getSystemUiVisibility();
    getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    getWindow().setStatusBarColor(statusBarColor);
    getWindow().setNavigationBarColor(navigationBarColor);
    if (Color.red(navigationBarColor) > 128)
      getWindow().getDecorView().setSystemUiVisibility(lFlags | View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
    else
      getWindow().getDecorView().setSystemUiVisibility(lFlags & ~View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
  }

  @Override
  public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
    if (requestCode == PERMISSIONS_CODE) {
      for (int r : grantResults) {
        if (r != PackageManager.PERMISSION_GRANTED) {
          if (onPermissionFail != null) {
            onPermissionFail.run();
          }
          onPermissionFail = null;
          onPermissionSuccess = null;
          return;
        }
      }
      if (onPermissionSuccess != null) {
        onPermissionSuccess.run();
      }
      onPermissionSuccess = null;
      onPermissionFail = null;
    }
    else
    {
      super.onRequestPermissionsResult(requestCode, permissions, grantResults);
    }
  }

  protected void askForPermissions(String[] permissions) {
    boolean ok = true;
    for (String s : permissions)
      if (checkSelfPermission(s) != PackageManager.PERMISSION_GRANTED)
        ok = false;

    if (!ok)
      requestPermissions(permissions, PERMISSIONS_CODE);
    else
      onRequestPermissionsResult(PERMISSIONS_CODE, null, new int[]{PackageManager.PERMISSION_GRANTED});
  }

  public static File getModel(File folder) {
    ArrayList<String> files = AbstractActivity.listFiles(folder);
    if (folder.getAbsolutePath().endsWith(Exporter.EXT_OBJ)) {
      for (String s : files) {
        File f = new File(s);
        if (f.getAbsolutePath().toLowerCase().endsWith(Exporter.EXT_OBJ))
          return f;
      }
      return folder;
    }
    if (folder.getAbsolutePath().endsWith(Exporter.EXT_PLY)) {
      for (String s : files) {
        File f = new File(s);
        if (f.getAbsolutePath().toLowerCase().endsWith(Exporter.EXT_PLY))
          return f;
        return folder;
      }
    }
    return null;
  }

  /**
   * The scans folder, Documents/Parallax, created when missing. (3D Live Scanner moved its old
   * "Models" folders here; Parallax is a separate app and leaves another app's folders alone:
   * Settings > Import scans copies models in instead, see ScanImporter.)
   */
  public static String getScansPath() {
    String dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOCUMENTS).getPath() + NEW_MODEL_DIRECTORY;

    if (new File(dir).mkdir())
      Log.d(TAG, "Directory " + dir + " created");
    try {
      if (new File(new File(dir), ".nomedia").createNewFile())
        Log.d(TAG, ".nomedia in  " + dir + " created");
    } catch (Exception e) {
      e.printStackTrace();
    }

    return dir;
  }

  /**
   * The live scan dataset (per-frame JPEG, pose, point cloud, mesh preview and .tms
   * files, plus the model written when a scan is saved).
   *
   * It lives in app-specific storage, not in Documents/Parallax: on Android 11+
   * every file created in shared storage goes through the FUSE daemon and cost about
   * 25 ms on the S20 FE, which limited the live fusion rate (docs/TESTING.md, step 4).
   * Finished models are copied to Documents/Parallax (ScanStore), so users find them where they
   * always were.
   *
   * debug.scanner.dataset (read once per process) picks the location for measurements:
   * "external" (default, getExternalFilesDir: readable over USB with adb pull),
   * "files" (getFilesDir) or "documents" (the old location).
   */
  public static File getTempPath() {
    File dir = new File(getDatasetRoot(), TEMP_DIRECTORY);
    if (dir.mkdirs())
      Log.d(TAG, "Directory " + dir + " created");
    return dir;
  }

  /** The scans that are not completely in Documents yet. */
  public static synchronized ScanStore getStore() {
    if (sStore == null)
      sStore = new ScanStore(getDatasetRoot(), getTempPath(), new File(getScansPath()));
    return sStore;
  }

  /**
   * The last step of a job: saves a scan as its marker says. FileManager then opens the model and
   * shows the text (takeResult). False if it could not be saved: it stays in the store.
   */
  protected static boolean saveScan(Context context, File scan) {
    boolean simpler = getStore().getTodo(scan).equals(ScanStore.SIMPLER_MODEL);
    File saved = getStore().save(scan);
    if (saved == null)
      return false;
    setResult(context, saved, simpler ? context.getString(R.string.simpler_model) :
            context.getString(R.string.data_saved) + " " + saved.getName());
    return true;
  }

  /** What FileManager shows after a job: a model to open (or null) and a text. */
  protected static void setResult(Context context, File saved, String text) {
    String error = JNI.takeError();
    PreferenceManager.getDefaultSharedPreferences(context).edit().putString(RESULT_KEY, saved == null ? "" : saved.getPath())
            .putString(RESULT_TEXT_KEY, error.isEmpty() ? text : text + "\n" + error).commit();
  }

  /** RESULT_KEY (path) or RESULT_TEXT_KEY of the job that has just ended, or "". */
  protected String takeResult(String key) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    String value = pref.getString(key, "");
    if (!value.isEmpty())
      pref.edit().remove(key).commit();
    return value;
  }

  /** The dataset directory of app versions before step 4 (in Documents). */
  public static File getLegacyTempPath() {
    return new File(getScansPath(), TEMP_DIRECTORY);
  }

  /** True for the live dataset directory, now or in an older app version. */
  public static boolean isTempPath(File file) {
    String path = file.getAbsolutePath();
    return (path.compareTo(getTempPath().getAbsolutePath()) == 0) ||
           (path.compareTo(getLegacyTempPath().getAbsolutePath()) == 0);
  }

  private static File getDatasetRoot() {
    String mode = getDatasetMode();
    Context context = sAppContext;
    if ((context == null) || mode.equals("documents"))
      return new File(getScansPath());
    if (mode.equals("files"))
      return context.getFilesDir();
    File external = context.getExternalFilesDir(null);
    return external != null ? external : context.getFilesDir();
  }

  private static synchronized String getDatasetMode() {
    if (sDatasetMode == null) {
      String value = getSystemProperty("debug.scanner.dataset");
      sDatasetMode = (value.equals("files") || value.equals("documents")) ? value : "external";
      Log.i(TAG, "Live dataset in " + sDatasetMode + " storage");
    }
    return sDatasetMode;
  }

  /** An Android system property ("" if unset or unreadable), through the getprop tool. */
  public static String getSystemProperty(String name) {
    try {
      Process process = Runtime.getRuntime().exec(new String[] {"getprop", name});
      String value;
      try (BufferedReader reader = new BufferedReader(new InputStreamReader(process.getInputStream()))) {
        value = reader.readLine();
      }
      process.waitFor();
      return value == null ? "" : value.trim();
    } catch (Exception e) {
      Log.w(TAG, name + " not readable", e);
      return "";
    }
  }

  /**
   * Debug builds only: failures to force for recovery tests, from
   * setprop debug.scanner.fail rebuild,texturize,documents,kill12,full12 (read once per process).
   * "rebuild": our engine fails; "texturize": native texturing fails; "kill12": the app is killed before the
   * 12th change to a file while saving (IO.step); "full12": from there on every change fails;
   * "documents": the write check of Documents/Parallax fails.
   */
  public static synchronized String getDebugFailures() {
    if (sDebugFailures == null) {
      sDebugFailures = BuildConfig.DEBUG ? getSystemProperty("debug.scanner.fail") : "";
      Matcher at = Pattern.compile("(kill|full)(\\d+)").matcher(sDebugFailures);
      if (at.find()) {
        AtomicInteger steps = new AtomicInteger();
        IO.onStep = () -> {
          if (steps.incrementAndGet() < Integer.parseInt(at.group(2)))
            return;
          if (at.group(1).equals("kill"))
            android.os.Process.killProcess(android.os.Process.myPid());
          throw new IllegalStateException("debug.scanner.fail " + at.group());
        };
      }
      if (!sDebugFailures.isEmpty())
        Log.w(TAG, "debug.scanner.fail: " + sDebugFailures);
    }
    return sDebugFailures;
  }

  public static boolean isDebugFailure(String what) {
    return getDebugFailures().contains(what);
  }

  /**
   * Whether new files can be written in Documents/Parallax. The live dataset is in
   * app-specific storage, so the scan itself would work; but the model has to end up in
   * Documents, and a folder there created by another install is not writable (scoped
   * storage). Checked before a scan starts, as the old dataset location did implicitly.
   */
  public static boolean isDocumentsWritable() {
    if (isDebugFailure("documents")) {
      Log.w(TAG, "debug.scanner.fail documents: Documents treated as not writable");
      return false;
    }
    File probe = new File(getScansPath(), ".write_test");
    try (java.io.FileOutputStream out = new java.io.FileOutputStream(probe)) {
      out.write(0);
    } catch (Exception e) {
      Log.e(TAG, "Documents not writable: " + e);
      return false;
    }
    return probe.delete() || true;
  }

}
