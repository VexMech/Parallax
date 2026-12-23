package com.lvonasek.arcore3dscanner.ui;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.preference.PreferenceManager;
import android.util.Log;

import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.main.JNI;

import java.io.File;

/**
 * Runs saving and post-processing (rebuild, Tango3DR texturing, Poisson) of a scan, one job at a
 * time. What is left to do for a scan is in ScanStore, not here.
 *
 * It is a foreground service of type dataSync ("local file processing"), so the system
 * does not stop it when the user leaves the app during the minutes the work can take
 * (review A4; targetSdk 34+ requires the type). The work itself runs on a background
 * thread; the notification shows the same progress text as the file manager.
 *
 * Process lifetime (unchanged on purpose): the native side keeps all scan state in one
 * static object (static oc::App in app.cc), so every flow ends by restarting the
 * process: restart() calls System.exit(0), Android then recreates the task and
 * FileManager.onResume goes on with what ScanStore has. Replacing this needs an explicit
 * native Reset() first; see docs/TESTING.md.
 */
public class Service extends android.app.Service
{
  private static final String CHANNEL_ID = "processing";
  private static final int NOTIFICATION_ID = 1;
  private static final String TAG = "arcore_app";

  private static Runnable action;
  private static File cancellable;
  private static String message;
  private static String messageNotification;
  private static Service service;

  @Override
  public synchronized void onCreate() {
    super.onCreate();
    AbstractActivity.setAppContext(this);
    AbstractActivity.getDebugFailures();
    service = this;
    message = "";

  }

  @Override
  public int onStartCommand(Intent intent, int flags, int startId)
  {
    // Started with startForegroundService: go to the foreground at once, whatever
    // happens next (the system kills the app if this is not done within seconds).
    startInForeground(messageNotification);
    if (!isRunning()) {
      Log.w(TAG, "Service started without a job, stopping");
      stopSelf();
      return START_NOT_STICKY;
    }
    new Thread(() -> {
      while(isRunning()) {
        setMessage(JNI.getEvent(Service.this.getResources()));
        updateNotification();
        try
        {
          Thread.sleep(1000);
        } catch (Exception e)
        {
          e.printStackTrace();
        }
      }
    }, "service-progress").start();
    new Thread(Service::runJob, "service-job").start();
    // The job cannot survive the death of its process, so do not ask the system to
    // restart the service.
    return START_NOT_STICKY;
  }

  @Override
  public IBinder onBind(Intent intent)
  {
    return null;
  }

  private void startInForeground(String text) {
    Notification notification = buildNotification(text);
    try {
      if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
        startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
      } else {
        startForeground(NOTIFICATION_ID, notification);
      }
    } catch (Exception e) {
      // e.g. ForegroundServiceStartNotAllowedException: the job still runs as a
      // normal service, as it did before.
      Log.e(TAG, "startForeground failed", e);
    }
  }

  private Notification buildNotification(String text) {
    NotificationManager manager = getSystemService(NotificationManager.class);
    if (manager.getNotificationChannel(CHANNEL_ID) == null) {
      NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
              getString(R.string.notification_channel), NotificationManager.IMPORTANCE_LOW);
      manager.createNotificationChannel(channel);
    }
    Intent open = new Intent(this, Initializator.class);
    open.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
    PendingIntent pending = PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE);
    String title = text == null ? getString(R.string.app_name) : text;
    return new Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_stat_parallax)
            .setContentTitle(title)
            .setContentText(message == null ? "" : message)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setContentIntent(pending)
            .build();
  }

  private void updateNotification() {
    try {
      NotificationManager manager = getSystemService(NotificationManager.class);
      manager.notify(NOTIFICATION_ID, buildNotification(messageNotification));
    } catch (Exception e) {
      e.printStackTrace();
    }
  }

  /**
   * Starts a job. toCancel: the scan the user may stop it for (see getCancellable), or null.
   * False if another job is running.
   */
  public static synchronized boolean process(String text, AbstractActivity activity, File toCancel, Runnable job)
  {
    if (action != null)
      return false;
    action = job;
    cancellable = toCancel;
    message = "";
    messageNotification = text;
    activity.runOnUiThread(() -> {
      try {
        activity.startForegroundService(new Intent(activity, Service.class));
      } catch (IllegalStateException notAllowed) {
        // ForegroundServiceStartNotAllowedException (Android 12+, a subclass) when the
        // app is already in the background, e.g. Home pressed during the save flow. Run
        // the job anyway, without the service (as before step 3).
        Log.e(TAG, "Foreground service not allowed, running the job without it", notAllowed);
        new Thread(Service::runJob, "service-job").start();
      }
    });
    return true;
  }

  private static void runJob()
  {
    action.run();
    synchronized (Service.class) {
      action = null;
      if (service != null)
        service.stopSelf();
    }
  }

  /** Ends a job that used the native code. Deliberate process restart, see the class comment. */
  public static synchronized void restart()
  {
    if (service != null)
      service.stopSelf();
    System.exit(0);
  }

  public static synchronized boolean isRunning()
  {
    return action != null;
  }

  /** The scan whose processing may be stopped now, or null. */
  public static synchronized File getCancellable()
  {
    return cancellable;
  }

  public static synchronized String getMessage()
  {
    return messageNotification + "\n" + message;
  }

  private static synchronized void setMessage(String msg)
  {
    message = msg;
  }
}
