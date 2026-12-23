package com.lvonasek.arcore3dscanner.main;

import android.util.Log;

import com.lvonasek.utils.IO;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;

/**
 * Runs once after an update from a version without ScanStore (before 2026-12-23), which kept the
 * state of a job in the preferences and moved files one by one: gives what it left unfinished to
 * ScanStore. Can be deleted when nobody updates from such a version any more.
 */
public final class OldScans {
  private static final String BACKUP = ".replaced", DELETED = ".#$%", TAG = "arcore_app";
  private static final int SAVE = 2;

  private final ScanStore store;

  private OldScans(ScanStore store) {
    this.store = store;
  }

  /** The values of the old preferences: running (0: no job, 2: a live scan was being saved, -2: saved, 1: a
   *  model was being made, -1: made), link (that model), job (the scan it is made of), savedAs (the
   *  name in Documents it was being moved to), keepDataset (the model is a simpler one) and later
   *  (save the scan as a dataset). False if the storage is full: to be called again. */
  public static boolean pickUp(ScanStore store, int running, String link, String job, String savedAs, boolean keepDataset, boolean later) {
    OldScans old = new OldScans(store);
    boolean ok = true;
    for (File f : list(store.documents)) {
      String name = f.getName();
      if (name.startsWith(".") && name.endsWith(BACKUP)) { //set aside while a model of that name was saved
        File original = new File(store.documents, name.substring(1, name.length() - BACKUP.length()));
        if (original.exists())
          IO.deleteRecursive(f);
        else
          ok &= IO.rename(f, original);
      } else if (name.endsWith(Exporter.EXT_DATASET) && isEmpty(f))
        IO.deleteRecursive(f); //a move that had only just started
    }
    File live = store.live, model = new File(link);
    if (store.isUnfinished(live))
      ok &= old.bringBack(live, store.getValue(live), savedAs);
    else if (Math.abs(running) == SAVE)
      ok &= old.finish(live, savedAs, later ? ScanStore.DATASET : ScanStore.PROCESS, "0");
    else if ((running < 0) && live.equals(model.getParentFile())) {
      if (model.exists())
        ok &= old.finish(live, savedAs, keepDataset ? ScanStore.SIMPLER_MODEL : ScanStore.MODEL, model.getName());
      else if (keepDataset)
        ok &= old.finish(live, savedAs, ScanStore.DATASET, "");
      else
        ok &= !live.exists() || store.remove(live); //the model was moved last
    } else if ((running > 0) && live.getPath().equals(job))
      ok &= old.finish(live, savedAs, ScanStore.PROCESS, "0");
    for (File f : list(store.root)) {
      String name = f.getName();
      if (name.contains(DELETED))
        IO.deleteRecursive(f);
      else if (name.startsWith(ScanStore.PREFIX) && !name.endsWith(ScanStore.TRASH)) {
        if (store.isUnfinished(f))
          ok &= old.bringBack(f, store.getValue(f), name.substring(ScanStore.PREFIX.length()));
        else
          ok &= old.finish(f, name.substring(ScanStore.PREFIX.length()), ScanStore.DATASET, "");
      }
    }
    return ok;
  }

  /** A scan without a marker: it was being moved to Documents as a dataset, or marks it. */
  private boolean finish(File scan, String savedAs, String todo, String value) {
    if (!scan.exists())
      return true;
    boolean model = todo.equals(ScanStore.MODEL) || todo.equals(ScanStore.SIMPLER_MODEL), pictures = false;
    for (File f : list(scan))
      pictures |= f.getName().endsWith(".jpg");
    if (!model && !pictures)
      return store.remove(scan); //everything is in Documents: the rest was being deleted
    File dataset = model ? null : findMoved(scan, savedAs);
    if (dataset == null) {
      boolean ok = bringBack(scan, value, savedAs); //if not: a model that is not complete is made again
      return store.mark(scan, todo, value) && ok;
    }
    for (File f : list(scan)) {
      File moved = new File(dataset, f.getName()), part = new File(dataset, f.getName() + ".part");
      if (f.isFile() && !f.getName().endsWith(".bin") && (!moved.exists() || (moved.length() < f.length())))
        if (!IO.copyFile(f, part) || !IO.rename(part, moved))
          return false;
    }
    Log.i(TAG, "Interrupted move of " + scan + " to " + dataset + " finished");
    return store.remove(scan);
  }

  /** The dataset in Documents that some files of this scan were moved to, or null. */
  private File findMoved(File scan, String savedAs) {
    for (File dataset : list(store.documents)) {
      if (!dataset.getName().endsWith(Exporter.EXT_DATASET))
        continue;
      if (dataset.getName().equals(savedAs + Exporter.EXT_DATASET))
        return dataset;
      for (File f : list(scan))
        if (f.getName().endsWith(".jpg") && new File(dataset, f.getName()).exists()) { //the same picture, copied in blocks of 64 KB
          File moved = new File(dataset, f.getName());
          if (((moved.length() == f.length()) || (moved.length() >= 1 << 16)) && isStart(moved, f))
            return dataset;
          break;
        }
    }
    return null;
  }

  /** Moves the files of a model back that were moved to Documents before the model itself. False if
   *  the storage is full. */
  private boolean bringBack(File scan, String value, String savedAs) {
    File model = new File(scan, value);
    if (value.contains("/") || !model.isFile())
      return true; //a new marker, no model yet, or it was moved: ScanStore.save finds it
    boolean ok = true;
    File copy = new File(store.documents, savedAs + value.substring(value.lastIndexOf('.')));
    if (copy.isFile() && (copy.length() <= model.length()))
      IO.deleteRecursive(copy); //it was being copied
    for (int i = 0; i < 2; i++) //the .mtl, then the textures it names
      for (String s : Exporter.getObjResources(model)) {
        File moved = new File(store.documents, s), original = new File(scan, s);
        if (moved.isFile() && !original.exists())
          ok &= IO.move(moved, original);
        else if (moved.isFile() && isStart(moved, original))
          IO.deleteRecursive(moved);
      }
    return ok;
  }

  private static boolean isEmpty(File dir) {
    for (File f : list(dir))
      if (f.length() > 0)
        return false;
    return dir.isDirectory();
  }

  /** Whether a file is a complete copy of another one, or an interrupted one. */
  private static boolean isStart(File copy, File file) {
    try (InputStream a = new BufferedInputStream(new FileInputStream(copy)); InputStream b = new BufferedInputStream(new FileInputStream(file))) {
      for (int c = a.read(); c >= 0; c = a.read())
        if (c != b.read())
          return false;
      return true;
    } catch (IOException e) {
      return false;
    }
  }

  private static File[] list(File dir) {
    File[] files = dir.listFiles();
    if (files == null)
      return new File[0];
    Arrays.sort(files);
    return files;
  }
}
