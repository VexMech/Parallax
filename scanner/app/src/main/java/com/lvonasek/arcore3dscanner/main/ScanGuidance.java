package com.lvonasek.arcore3dscanner.main;

import android.content.res.Resources;

import com.lvonasek.arcore3dscanner.R;

/**
 * On-screen scanning message. The native side (common/arcore/guidance.h) decides which one.
 * Camera-only depth needs sideways motion (parallax), so every message says to move that way.
 */
public final class ScanGuidance {

  // Must match oc::ScanHint in common/arcore/guidance.h
  static final int HINT_NONE = 0;
  static final int HINT_TOO_FAST = 1;
  static final int HINT_TURNING = 2;
  static final int HINT_FEW_FEATURES = 3;
  static final int HINT_DARK = 4;
  static final int HINT_LITTLE_DEPTH = 5;
  static final int HINT_WAITING = 6;

  private ScanGuidance() {}

  private static native int nativeGetHint();

  /** Current hint text, or "" when there is nothing to say. */
  static String getHint(Resources r) {
    int hint;
    try {
      hint = nativeGetHint();
    } catch (UnsatisfiedLinkError e) {
      return "";
    }
    String reason;
    switch (hint) {
      case HINT_TOO_FAST:
        reason = r.getString(R.string.hint_too_fast);
        break;
      case HINT_TURNING:
        return r.getString(R.string.hint_turning);
      case HINT_FEW_FEATURES:
        reason = r.getString(R.string.hint_few_features);
        break;
      case HINT_DARK:
        reason = r.getString(R.string.hint_dark);
        break;
      case HINT_LITTLE_DEPTH:
        reason = r.getString(R.string.hint_little_depth);
        break;
      case HINT_WAITING:
        return r.getString(R.string.hint_waiting);
      default:
        return "";
    }
    return reason + "\n" + r.getString(R.string.hint_move_sideways);
  }
}
