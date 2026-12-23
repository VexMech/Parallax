package android.util;

/** Stands in for Android's Log, so that ScanStore and IO run on the PC. */
public class Log {
  public static int d(String tag, String text) { return 0; }
  public static int i(String tag, String text) { return 0; }
  public static int w(String tag, String text) { return 0; }
  public static int e(String tag, String text) { return 0; }
  public static int e(String tag, String text, Throwable t) { return 0; }
}
