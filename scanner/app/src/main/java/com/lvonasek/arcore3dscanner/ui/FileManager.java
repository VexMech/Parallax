package com.lvonasek.arcore3dscanner.ui;

import android.Manifest;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.preference.PreferenceManager;
import android.text.Html;
import android.util.Log;
import android.view.LayoutInflater;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.GridView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import com.google.ar.core.ArCoreApk;
import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ml.AiDepth;
import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.arcore3dscanner.main.Main;
import com.lvonasek.arcore3dscanner.main.OldScans;
import com.lvonasek.arcore3dscanner.main.ScanStore;
import com.lvonasek.utils.Compatibility;
import com.lvonasek.utils.IO;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class FileManager extends AbstractActivity implements View.OnClickListener {
  private FileAdapter mAdapter;
  private GridView mList;
  private Button mAdd;
  private Button mCancel;
  private CheckBox mCheckbox;
  private ProgressBar mProgress;
  private TextView mText;
  private RelativeLayout mHeader;
  private LinearLayout mOptions;
  private TextView mName;
  private View mPosition;
  private View mRename;
  private View mShare;
  private static boolean allowedToAskForPermissions = true;
  private static boolean sArCoreMessageShown = false;
  // scans this process could not save: not tried again until the user says so
  private static final Set<String> sNotSaved = Collections.synchronizedSet(new HashSet<>());
  private static boolean sOldScansTried = false;
  private Dialog mNotSaved;
  private final Runnable mUpdate = this::proceed;
  private boolean mArCoreInstallRequested = false;
  private static final int NOTIFICATION_PERMISSION_CODE = 1988;

  @Override
  protected void onCreate(Bundle savedInstanceState)
  {
    super.onCreate(savedInstanceState);
    setContentView(R.layout.activity_files);

    boolean showPro = Compatibility.isPlayStoreSupported(this) && !isProVersion(this);
    findViewById(R.id.settings).setOnClickListener(this);

    mName = findViewById(R.id.name);
    mRename = findViewById(R.id.rename);
    mPosition = findViewById(R.id.position);
    mShare = findViewById(R.id.share);
    mHeader = findViewById(R.id.header);
    mOptions = findViewById(R.id.options);
    mPosition.setOnClickListener(this);
    mRename.setOnClickListener(this);
    mShare.setOnClickListener(this);
    findViewById(R.id.delete).setOnClickListener(this);

    mAdd = findViewById(R.id.add_button);
    mCancel = findViewById(R.id.service_cancel);
    mCheckbox = findViewById(R.id.checkbox);
    mList = findViewById(R.id.list);
    mText = findViewById(R.id.info_text);
    mProgress = findViewById(R.id.progressBar);
    mAdd.setOnClickListener(this);
    mCancel.setOnClickListener(this);

    int columns = 3;
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    columns = pref.getInt(getString(R.string.pref_layout), columns);
    useMoreTextures(pref);

    mAdapter = new FileAdapter(this, columns);
    mList.setOnTouchListener((view, event) -> {
      mAdapter.forwardTouch(event);
      return false;
    });
  }

  /** Up to 8 textures (fewer with little memory) instead of 4, once: 4 was only the old default. Later choices stay. */
  private void useMoreTextures(SharedPreferences pref)
  {
    String done = "more_textures", key = getString(R.string.pref_textures);
    if (pref.getBoolean(done, false))
      return;
    SharedPreferences.Editor e = pref.edit().putBoolean(done, true);
    if (pref.getString(key, "4").equals("4"))
      e.putString(key, "-1");
    e.apply();
  }

  @Override
  public void onBackPressed()
  {
    if (AiDepth.cancelIfRunning(this))
      return; // optional AI depth (step 5): skip it, the post-processing goes on without it
    if (Service.isRunning()) {
      moveTaskToBack(true);
    } else if (mProgress.getVisibility() == View.VISIBLE) {
      System.exit(0);
    } else if (mAdapter.hasParent()) {
      mAdapter.toParent();
    } else if (mAdapter.getSelected() != null) {
      mAdapter.update();
    } else {
      moveTaskToBack(true);
    }
  }

  @Override
  public int getNavigationBarColor() {
        return Color.BLACK;
    }

  @Override
  public int getStatusBarColor() {
    return Color.argb(255, 48, 48, 48);
  }

  @Override
  protected void onPause()
  {
    ScanImporter.setOnFinished(null);
    mText.removeCallbacks(mUpdate);
    super.onPause();
  }

  @Override
  protected void onResume()
  {
    super.onResume();
    //Settings > Import scans finished while the list is shown: show the new models, go on with scans
    ScanImporter.setOnFinished(this::proceed);
    proceed();
  }

  /** Shows the running job, else goes on with a scan that is not finished, else shows the model the
   *  last job saved, else the list. */
  void proceed()
  {
    mText.removeCallbacks(mUpdate);
    mAdd.setVisibility(View.VISIBLE);
    mCancel.setVisibility(View.GONE);
    mProgress.setVisibility(View.GONE);
    if (Service.isRunning()) {
      showJob();
      return;
    }
    if (ScanImporter.isRunning()) { //a job would end it: called again when it is done
      setupPermissions();
      return;
    }
    String text = takeResult(RESULT_TEXT_KEY);
    if (!text.isEmpty())
      Toast.makeText(this, text, Toast.LENGTH_LONG).show();
    if (pickUpOldScans())
      return;
    List<File> notSaved = new ArrayList<>();
    for (File scan : getStore().unfinished()) {
      if (!sNotSaved.contains(scan.getName()) && finishScan(scan))
        return;
      if (sNotSaved.contains(scan.getName()))
        notSaved.add(scan);
    }
    String saved = takeResult(RESULT_KEY);
    if (new File(saved).exists() && !saved.endsWith(Exporter.EXT_DATASET)) {
      showProgress();
      startActivity(new Intent(this, Main.class).putExtra(FILE_KEY, saved));
      return;
    }
    showNotSaved(notSaved);
    setupPermissions();
  }

  /** Once after an update: what a version without ScanStore left. False if there is nothing. */
  private boolean pickUpOldScans()
  {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    if (!pref.contains("service_running") || sOldScansTried)
      return false;
    sOldScansTried = true;
    Service.process(getString(R.string.saving), this, null, () -> {
      if (OldScans.pickUp(getStore(), pref.getInt("service_running", 0), pref.getString("service_link", ""),
              pref.getString("service_attempt_of", ""), pref.getString("service_saving_as", ""),
              pref.getBoolean("service_keep_dataset", false), isPostProcessLaterOn(this)))
        pref.edit().remove("service_running").commit();
    });
    showJob();
    return true;
  }

  private void showJob()
  {
    mAdd.setVisibility(View.GONE);
    mList.setVisibility(View.GONE);
    mOptions.setVisibility(View.GONE);
    File scan = Service.getCancellable();
    boolean cancellable = (scan != null) && getStore().getTodo(scan).equals(ScanStore.PROCESS);
    mCancel.setVisibility(cancellable ? View.VISIBLE : View.GONE);
    mText.setVisibility(View.VISIBLE);
    mText.setText(getString(R.string.working) + "\n\n" + Service.getMessage());
    mText.postDelayed(mUpdate, 1000);
  }

  /** The next step of a scan that is not completely in Documents. False if there is none. */
  private boolean finishScan(File scan)
  {
    ScanStore store = getStore();
    if (store.getTodo(scan).equals(ScanStore.PROCESS)) {
      if (store.startAttempt(scan)) {
        showProgress();
        startActivity(new Intent(this, Main.class).putExtra(FILE_KEY, scan.getPath()));
        return true;
      }
      Toast.makeText(this, R.string.processing_failed, Toast.LENGTH_LONG).show();
      if (!store.giveUp(scan))
        sNotSaved.add(scan.getName());
      if (!store.isUnfinished(scan) || sNotSaved.contains(scan.getName()))
        return false;
    }
    Service.process(getString(R.string.saving), this, null, () -> {
      if (!saveScan(this, scan) && !store.getTodo(scan).equals(ScanStore.PROCESS))
        sNotSaved.add(scan.getName());
    });
    showJob();
    return true;
  }

  /** Scans that could not be saved, one after the other: the user can free some storage and try
   *  again, or delete it. */
  private void showNotSaved(List<File> scans)
  {
    if (mNotSaved != null)
      mNotSaved.dismiss();
    if (scans.isEmpty())
      return;
    File scan = scans.get(0);
    List<File> others = scans.subList(1, scans.size());
    AlertDialog.Builder dialog = new AlertDialog.Builder(this);
    dialog.setTitle(getStore().getTime(scan));
    dialog.setMessage(R.string.scan_not_saved);
    dialog.setPositiveButton(R.string.try_again, (d, which) -> {
      sNotSaved.clear();
      proceed();
    });
    dialog.setNeutralButton(R.string.scan_not_saved_delete, (d, which) -> confirmDelete(scan, others));
    dialog.setNegativeButton(R.string.later, (d, which) -> showNotSaved(others));
    mNotSaved = show(dialog);
  }

  private void confirmDelete(File scan, List<File> others)
  {
    AlertDialog.Builder dialog = new AlertDialog.Builder(this);
    dialog.setTitle(getString(R.string.scan_not_saved_delete) + ": " + getStore().getTime(scan));
    dialog.setMessage(R.string.continue_question);
    dialog.setPositiveButton(android.R.string.ok, (d, which) -> {
      new Thread(() -> getStore().remove(scan)).start();
      showNotSaved(others);
    });
    dialog.setNegativeButton(android.R.string.cancel, (d, which) -> showNotSaved(others));
    mNotSaved = show(dialog);
  }

  private Dialog show(AlertDialog.Builder dialog)
  {
    Dialog d = dialog.create();
    d.getWindow().setBackgroundDrawable(getDrawable(R.drawable.background_dialog));
    d.show();
    return d;
  }

  public void refreshUI()
  {
    String link = "https://github.com/Zoryc/Parallax#privacy";
    String info = getString(R.string.info).replaceAll("\n", "<br>");
    info = info.replaceAll("#BEGIN#", "<a href=" + link + ">").replaceAll("#END#", "</a>");
    info = info.replaceAll("\"Models\"", "\"Documents/Parallax\"");

    AlertDialog d;
    String policyKey = "KEY_POLICY_ACCEPTED";
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    if (!pref.getBoolean(policyKey, false) && !Compatibility.isPlayStoreSupported(this)) {
      mAdd.setVisibility(View.GONE);
      mCancel.setVisibility(View.VISIBLE);
      mCheckbox.setVisibility(View.VISIBLE);
      mCheckbox.setOnCheckedChangeListener((buttonView, isChecked) -> mCancel.setBackgroundResource(isChecked ? R.drawable.background_button : R.drawable.background_button_selected));
      mList.setVisibility(View.GONE);
      mCancel.setBackgroundResource(R.drawable.background_button_selected);
      mCancel.setText(android.R.string.ok);
      mCancel.setOnClickListener(view -> {
        if (mCheckbox.isChecked()) {
          SharedPreferences.Editor e = pref.edit();
          e.putBoolean(policyKey, true);
          e.apply();
          refreshUI();
        }
      });
      mText.setText(Html.fromHtml(info, Html.FROM_HTML_MODE_LEGACY));
      mText.setOnClickListener(v -> openURL(FileManager.this, link));
      return;
    } else if (Initializator.isFirst() && Compatibility.isPlayStoreSupported(this)) {
      LayoutInflater inflater = (LayoutInflater)getSystemService(Context.LAYOUT_INFLATER_SERVICE);
      View view = inflater.inflate(R.layout.dialog_start, null);

      TextView text = view.findViewById(R.id.info);
      text.setText(Html.fromHtml(info, Html.FROM_HTML_MODE_LEGACY));
      text.setOnClickListener(v -> openURL(FileManager.this, link));

      AlertDialog.Builder dialog = new AlertDialog.Builder(this);
      dialog.setView(view);

      d = dialog.create();
      d.getWindow().setBackgroundDrawable(getDrawable(R.drawable.background_dialog));
      d.show();

      if (!Compatibility.isGoogleDepthSupported(this) && !Compatibility.hasToFSensor(this)) {
        d.findViewById(R.id.lowend_device).setVisibility(View.VISIBLE);
      }
    }

    long time = System.currentTimeMillis();
    mCancel.setVisibility(View.GONE);
    mCheckbox.setVisibility(View.GONE);
    mList.setVisibility(View.VISIBLE);
    mText.setOnClickListener(null);
    mText.setText(R.string.wait);
    mText.setVisibility(mAdapter.isEmpty() ? View.VISIBLE : View.GONE);
    new Thread(() -> {

      //update file structure
      getStore().sweep();
      if (!ScanImporter.isRunning())
        ScanImport.sweep(new File(getScansPath())); //an import killed half-way
      Exporter.makeStructure(getScansPath());

      //get list of files
      runOnUiThread(() -> {
        mAdapter.update();
        Log.d(TAG, "Listing files took " + (System.currentTimeMillis() - time) + "ms");

        mText.setText(R.string.no_data);
        mText.setVisibility(mAdapter.getCount() == 0 ? View.VISIBLE : View.GONE);
        mList.setAdapter(mAdapter);
        mAdd.setVisibility(View.VISIBLE);
        mProgress.setVisibility(View.GONE);

        mAdapter.notifyDataSetChanged();
        if (mAdapter.getCount() > 0) {
          mList.setSelection(0);
        }
      });
    }).start();
  }

  /**
   * Makes sure "Google Play Services for AR" is installed and up to date on phones
   * that support ARCore. Detection uses ArCoreApk, not the presence of the Play Store
   * (the APK is sideloaded from GitHub). Returns false while an install/update is in
   * progress; setupPermissions runs again from onResume when the user comes back.
   */
  private boolean checkArCoreInstalled() {
    if (!Compatibility.isArCoreSupported(this)) {
      // Phones without ARCore support use AR Engine if it applies (Huawei/Honor);
      // otherwise there is no AR back end: say so once, saved models still open.
      if (!Compatibility.shouldUseHuawei(this) && !sArCoreMessageShown) {
        sArCoreMessageShown = true;
        showArCoreMessage(R.string.arcore_unsupported);
      }
      return true;
    }
    try {
      ArCoreApk.InstallStatus status = ArCoreApk.getInstance().requestInstall(this, !mArCoreInstallRequested);
      if (status == ArCoreApk.InstallStatus.INSTALL_REQUESTED) {
        mArCoreInstallRequested = true;
        return false;
      }
      return true;
    } catch (Exception e) {
      // UnavailableUserDeclinedInstallationException, or no app store to install from
      // (UnavailableDeviceNotCompatibleException etc.).
      Log.e(TAG, "ARCore install/update not possible", e);
      mArCoreInstallRequested = false;
      if (!sArCoreMessageShown) {
        sArCoreMessageShown = true;
        boolean tooOld = Compatibility.getArCoreAvailability(this) == ArCoreApk.Availability.SUPPORTED_APK_TOO_OLD;
        showArCoreMessage(tooOld ? R.string.arcore_too_old : R.string.arcore_missing);
      }
      return true;
    }
  }

  private void showArCoreMessage(int message) {
    AlertDialog.Builder dialog = new AlertDialog.Builder(this);
    dialog.setTitle(R.string.app_name);
    dialog.setMessage(message);
    dialog.setPositiveButton(R.string.arcore_download, (d, which) ->
            openURL(this, "https://github.com/google-ar/arcore-android-sdk/releases/latest"));
    dialog.setNeutralButton(R.string.arcore_devices, (d, which) ->
            openURL(this, "https://developers.google.com/ar/devices"));
    dialog.setNegativeButton(android.R.string.ok, null);
    show(dialog);
  }

  protected void setupPermissions() {
    // ArCoreApk.checkAvailability can need up to ~2 s on a cold start: never wait for
    // it on the UI thread. Check in the background, then come back here. This must come
    // before the permission check below, which clears allowedToAskForPermissions: doing
    // it after showed "permissions required" instead of the system dialog on first launch.
    if (!Compatibility.isArCoreAvailabilityKnown()) {
      Compatibility.checkArCoreAvailabilityAsync(this, this::setupPermissions);
      return;
    }

    String[] permissions = {
            Manifest.permission.CAMERA,
            Manifest.permission.INTERNET
    };
    if (Build.VERSION.SDK_INT <= Build.VERSION_CODES.Q) {
      // Android 8-10: writing to Documents/Parallax needs the storage
      // permission, which was declared but never requested (saving failed there).
      permissions = new String[] {
              Manifest.permission.CAMERA,
              Manifest.permission.INTERNET,
              Manifest.permission.WRITE_EXTERNAL_STORAGE
      };
    }

    boolean ok = true;
    for (String s : permissions)
      if (checkSelfPermission(s) != PackageManager.PERMISSION_GRANTED)
        ok = false;

    if (!allowedToAskForPermissions && !ok) {
      mAdd.setVisibility(View.GONE);
      mCancel.setVisibility(View.VISIBLE);
      mList.setVisibility(View.GONE);
      mCancel.setText(android.R.string.ok);
      mCancel.setOnClickListener(view -> {
        allowedToAskForPermissions = true;
        setupPermissions();
      });
      mText.setText(R.string.permissions_required);
      return;
    } else {
      mAdd.setVisibility(View.VISIBLE);
      mList.setVisibility(View.VISIBLE);
      mCancel.setText(android.R.string.cancel);
      mCancel.setOnClickListener(this);
      mCancel.setVisibility(View.GONE);
      allowedToAskForPermissions = false;
    }

    if (!checkArCoreInstalled())
      return;

    long timestamp = System.currentTimeMillis();
    onPermissionFail = () -> {
      if (System.currentTimeMillis() - timestamp < 100) {
        Intent intent = new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS);
        Uri uri = Uri.fromParts("package", getPackageName(), null);
        intent.setData(uri);
        startActivity(intent);
      }
    };
    onPermissionSuccess = () -> {
      if (Initializator.hasFileIntent()) {
        showProgress();

        new Thread(() -> {

          int index = 0;
          File path;
          do {
            index++;
            path = new File(getScansPath(), "Import_" + index + ".obj");
          } while (path.exists());
          path.mkdirs();

          boolean success = IO.unzip(path.getAbsolutePath() + "/", Initializator.getFile(FileManager.this));
          File finalPath = path;
          runOnUiThread(() -> {
            if (success) {
              Intent intent = new Intent(FileManager.this, Main.class);
              intent.putExtra(AbstractActivity.FILE_KEY, finalPath.getAbsolutePath());
              startActivity(intent);
            } else {
              refreshUI();
            }
          });
        }).start();
      } else {
        // only here: with a file intent the app goes straight to Main, which would
        // hide the dialog while the "asked once" flag is already set
        requestNotificationPermissionOnce();
        refreshUI();
      }
    };
    askForPermissions(permissions);
  }

  /**
   * Android 13+: the saving / post-processing foreground service shows a notification;
   * ask once for permission to post it. Saving works without it (the notification is
   * then only visible in the task manager).
   */
  private void requestNotificationPermissionOnce() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU)
      return;
    if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED)
      return;
    String key = "KEY_NOTIFICATION_PERMISSION_ASKED";
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    if (pref.getBoolean(key, false))
      return;
    pref.edit().putBoolean(key, true).apply();
    requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, NOTIFICATION_PERMISSION_CODE);
  }

  public void showProgress()
  {
    try {
      mAdd.setVisibility(View.GONE);
      mProgress.setVisibility(View.VISIBLE);
    } catch (Exception e) {
      e.printStackTrace();
    }
  }

  @Override
  public void onClick(View v) {
    int id = v.getId();

    if (id == R.id.delete) {
      mAdapter.deleteModel();
    } else if (id == R.id.position) {
      mAdapter.showPosition();
    } else if (id == R.id.rename) {
      mAdapter.rename();
    } else if (id == R.id.share) {
      mAdapter.shareModel();
    } else if (id == R.id.add_button) {
      SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
      if (pref.getBoolean(getString(R.string.pref_gps), false)) {
        String[] permissions = {
                Manifest.permission.ACCESS_COARSE_LOCATION,
                Manifest.permission.ACCESS_FINE_LOCATION
        };
        onPermissionSuccess = this::startScanning;
        askForPermissions(permissions);
      } else {
        startScanning();
      }
    } else if (id == R.id.service_cancel) {
      if (AiDepth.cancelIfRunning(this))
        return; // optional AI depth (step 5): skip it, the post-processing goes on without it
      File scan = Service.getCancellable();
      if ((scan != null) && getStore().cancel(scan))
        Service.restart();
    } else if (id == R.id.settings) {
      startActivity(new Intent(this, Settings.class));
    }
  }


  private void startScanning()
  {
    if (ScanImporter.isBusy(this))
      return;
    if ((PreferenceManager.getDefaultSharedPreferences(this).getInt("service_running", 0) != 0) && getStore().hasFrames(getTempPath())) {
      //not picked up yet, a new scan would delete it
      Toast.makeText(this, R.string.scan_not_saved, Toast.LENGTH_LONG).show();
      sOldScansTried = false;
      proceed();
      return;
    }
    if (Compatibility.isArCoreSupported(this) && !Compatibility.isArCoreInstalled(this)) {
      // ARCore missing or too old: ask again (or explain why it cannot be installed).
      mArCoreInstallRequested = false;
      sArCoreMessageShown = false;
      checkArCoreInstalled();
      return;
    }
    AlertDialog.Builder builder = new AlertDialog.Builder(this);
    builder.setView(R.layout.dialog_scan);
    Dialog dialog = builder.create();
    dialog.getWindow().setBackgroundDrawable(getDrawable(R.drawable.background_dialog));
    dialog.show();

    ArrayList<Drawable> icons = new ArrayList<>();
    ArrayList<String> values = new ArrayList<>();
    if (Compatibility.isARSupported(this)) {
      icons.add(getDrawable(R.drawable.ic_type_face));
      values.add(getString(R.string.mode_face));
      icons.add(getDrawable(R.drawable.ic_type_scan));
      values.add(getString(R.string.mode_realtime));
      if (isProVersion(this)) {
        icons.add(getDrawable(R.drawable.ic_type_dataset));
        values.add(getString(R.string.mode_dataset));
      }
    }

    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(FileManager.this);
    ArrayAdapterWithIcons adapter = new ArrayAdapterWithIcons(this, values, icons);
    GridView list = dialog.findViewById(R.id.list);
    list.setAdapter(adapter);
    list.setOnTouchListener((v, event) -> event.getAction() == MotionEvent.ACTION_MOVE);
    list.setOnItemClickListener((adapterView, view, index, l) -> {
      dialog.dismiss();
      showProgress();

      String mode = values.get(index);
      SharedPreferences.Editor e = pref.edit();
      if (mode.compareTo(getString(R.string.mode_dataset)) == 0) {
        e.putBoolean(getString(R.string.pref_later), true);
        e.putString(getString(R.string.pref_mode), "realtime");
      } else if (mode.compareTo(getString(R.string.mode_face)) == 0) {
        e.putBoolean(getString(R.string.pref_later), false);
        e.putString(getString(R.string.pref_mode), "face");
      } else if (mode.compareTo(getString(R.string.mode_realtime)) == 0) {
        e.putBoolean(getString(R.string.pref_later), false);
        e.putString(getString(R.string.pref_mode), "realtime");
      }
      e.commit();

      startActivity(new Intent(FileManager.this, Main.class));
    });
  }

  public void setColumns(int count) {
    mList.setNumColumns(count);

    SharedPreferences.Editor e = PreferenceManager.getDefaultSharedPreferences(this).edit();
    e.putInt(getString(R.string.pref_layout), count);
    e.commit();
  }

  public void setOptions(int size) {
    boolean on = size > 0;
    mHeader.setVisibility(on ? View.INVISIBLE : View.VISIBLE);
    mOptions.setVisibility(on ? View.VISIBLE : View.GONE);

    if (on) {
      mName.setText(mAdapter.getSelected());
    }

    boolean more = size > 1;
    boolean ext = mAdapter.hasExtension();
    mPosition.setVisibility(!more && mAdapter.hasPosition() ? View.VISIBLE : View.GONE);
    mRename.setVisibility(!more ? View.VISIBLE : View.GONE);
    mShare.setVisibility(ext && !more ? View.VISIBLE : View.GONE);

    int background = Color.argb(128, 0, 153, 204);
    setWindow(on ? background : getStatusBarColor(), getNavigationBarColor());
  }
}
