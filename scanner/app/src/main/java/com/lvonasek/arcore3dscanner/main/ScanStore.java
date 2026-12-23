package com.lvonasek.arcore3dscanner.main;

import android.util.Log;

import com.lvonasek.utils.IO;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.text.DateFormat;
import java.text.ParseException;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.Properties;
import java.util.TreeMap;

/**
 * The scans that are not completely in Documents/Parallax yet: the only place that saves or
 * deletes a scan.
 *
 * Each has its own folder in app storage, with a marker file that says what is left to do. The
 * marker is written when the user saves a scan or exports a dataset. The folder is deleted only
 * when the result is complete in Documents, and a result gets its real name there only when it is
 * complete. So the app can be killed at any time: on the next start FileManager goes on with
 * unfinished(). Tested by tools/save_check, which kills it at every step.
 * A model that is not complete (isComplete) is not saved: it is made again, or the scan is saved.
 *
 * A scan is made into a model (PROCESS), then the model is saved (MODEL). DATASET saves the scan
 * itself. For an exported dataset the folder holds only the results; the dataset stays where it is.
 * Only one job (Service) works on the scans at a time.
 */
public class ScanStore {
  /** Make the model; the value counts how often that was started. */
  public static final String PROCESS = "process";
  /** Save the model file named by the value. */
  public static final String MODEL = "model";
  /** The same, but it is not as good as it should be: the scan is kept as a dataset too. */
  public static final String SIMPLER_MODEL = "modeldataset";
  /** Save the scan as a dataset. */
  public static final String DATASET = "dataset";

  static final String MARKER = ".unsaved";
  static final String PREFIX = "unsaved_";
  static final String TRASH = ".deleted";
  private static final int MAX_ATTEMPTS = 3;
  private static final String FIRST_FRAME = "00000000.jpg";
  private static final String RESERVE = MARKER + ".reserve";
  private static final String RESULT = "result";
  private static final String SOURCE = "source";
  private static final String SAVING = ".saving";
  private static final String TAG = "arcore_app";
  private static final String TIME = "yyyyMMdd_HHmmss";

  final File root, live, documents;
  /** Held while files are copied to Documents, which can take minutes: not by the UI thread. */
  private final Object saving = new Object();

  /** root: the app storage, live: the folder in it a scan is recorded into. */
  public ScanStore(File root, File live, File documents) {
    this.root = root;
    this.live = live;
    this.documents = documents;
  }

  /** The unfinished scans, oldest first. Not while a job runs. */
  public synchronized List<File> unfinished() {
    if (isUnfinished(live))
      release();
    List<File> output = new ArrayList<>();
    File[] files = root.listFiles();
    if (files != null) {
      Arrays.sort(files);
      for (File f : files)
        if (f.getName().startsWith(PREFIX) && !f.getName().endsWith(TRASH) && isUnfinished(f))
          output.add(f);
    }
    return output;
  }

  public boolean isUnfinished(File scan) {
    return new File(scan, MARKER).exists();
  }

  /** When the scan was saved, to show it. */
  public String getTime(File scan) {
    String name = scan.getName().substring(PREFIX.length());
    try {
      return DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(
              new SimpleDateFormat(TIME, Locale.US).parse(name));
    } catch (ParseException e) {
      return name;
    }
  }

  /** What is left to do for this scan. */
  public String getTodo(File scan) {
    Properties marker = read(scan);
    for (String todo : new String[] {MODEL, SIMPLER_MODEL, PROCESS})
      if (marker.containsKey(todo))
        return todo;
    return DATASET;
  }

  /** The value of getTodo(). */
  String getValue(File scan) {
    return read(scan).getProperty(getTodo(scan), "");
  }

  /** The folder with the frames: the scan itself, or the dataset that is exported. */
  public File getFrames(File scan) {
    String source = read(scan).getProperty(SOURCE);
    return source == null ? scan : new File(source);
  }

  public int getAttempt(File scan) {
    return Integer.parseInt(read(scan).getProperty(PROCESS, "0"));
  }

  /** False if the app has only a model of it (a face). */
  public boolean hasFrames(File scan) {
    return new File(getFrames(scan), FIRST_FRAME).exists();
  }

  /** Sets what is left to do. False if that could not be written (storage full): nothing changed. */
  public synchronized boolean mark(File scan, String todo, String value) {
    Properties marker = read(scan);
    marker.remove(MODEL);
    marker.remove(SIMPLER_MODEL);
    if (todo.equals(DATASET))
      marker.remove(PROCESS);
    marker.setProperty(todo, value);
    return write(scan, marker);
  }

  /** Empties the folder a scan is recorded into (sweep() deletes the files). False if it still
   *  holds an unfinished scan. */
  public synchronized boolean prepareLive() {
    if (isUnfinished(live) && (release() == null))
      return false;
    if ((live.exists() && !IO.rename(live, new File(live.getPath() + TRASH)) && !remove(live)) || !live.mkdirs())
      return false;
    //so a scan can be marked even when it filled the storage
    try (FileOutputStream out = new FileOutputStream(new File(live, RESERVE))) {
      out.write(new byte[1 << 21]);
      IO.sync(out.getFD());
    } catch (IOException e) {
      Log.w(TAG, "No space reserved: " + e);
    }
    return true;
  }

  /** Gives the space back that prepareLive() reserved. False if that is done already. */
  public static boolean freeReserve(File scan) {
    return new File(scan, RESERVE).delete();
  }

  /** Moves a marked scan out of the folder the next scan is recorded into. Null if that failed. */
  public synchronized File release() {
    File scan = new File(root, PREFIX + newName());
    return IO.rename(live, scan) ? scan : null;
  }

  /** Starts the export of a dataset. False if the storage is full. */
  public synchronized boolean export(File dataset) {
    File scan = new File(root, PREFIX + newName());
    File temp = new File(scan.getPath() + TRASH); //until it is marked
    Properties marker = new Properties();
    marker.setProperty(SOURCE, dataset.getAbsolutePath());
    marker.setProperty(PROCESS, "0");
    return temp.mkdirs() && write(temp, marker) && IO.rename(temp, scan);
  }

  /** Counts a new attempt to make the model. False if there is no point in another one. */
  public synchronized boolean startAttempt(File scan) {
    int attempt = getAttempt(scan);
    if (attempt > 0)
      Log.w(TAG, "The app was killed while processing " + scan + " (attempt " + attempt + ")");
    return (attempt < MAX_ATTEMPTS) && getFrames(scan).isDirectory() && mark(scan, PROCESS, "" + (attempt + 1));
  }

  /** An empty folder for the files of the model that is being made. */
  public File prepareResult(File scan) {
    File result = new File(scan, RESULT);
    IO.deleteRecursive(result);
    if (!result.mkdirs())
      Log.e(TAG, "Unable to create " + result);
    return result;
  }

  /** The model is made. False if it is not complete, or the storage is full: nothing changed. */
  public boolean setModel(File scan, File model, boolean simpler) {
    if (!isComplete(model))
      return false;
    try {
      for (File f : getModelFiles(model, model.getName()).values())
        try (RandomAccessFile file = new RandomAccessFile(f, "rw")) {
          IO.sync(file.getFD());
        }
    } catch (IOException e) {
      Log.e(TAG, model + " may not be written completely", e);
      return false;
    }
    return mark(scan, simpler ? SIMPLER_MODEL : MODEL, RESULT + "/" + model.getName());
  }

  /** Whether a model has any points, its .mtl and all textures (.mtl.png is only for old models). */
  public static boolean isComplete(File model) {
    if (model.getName().endsWith(Exporter.EXT_OBJ))
      for (String s : Exporter.getObjResources(model))
        if (!s.endsWith(".mtl.png") && (new File(model.getParent(), s).length() == 0))
          return false;
    try (BufferedReader in = new BufferedReader(new FileReader(model))) {
      for (String line = in.readLine(); line != null; line = in.readLine())
        if (line.startsWith("v ") || (line.startsWith("element vertex ") && !line.endsWith(" 0")))
          return true;
    } catch (IOException e) {
      Log.w(TAG, "No model: " + e);
    }
    return false;
  }

  /** Makes no model (any more): the scan is saved as a dataset instead, if there is anything to
   *  save that is not in Documents already. False if that failed (storage full). */
  public synchronized boolean giveUp(File scan) {
    if (getFrames(scan).equals(scan) && hasFrames(scan))
      return mark(scan, DATASET, "");
    return remove(scan);
  }

  /** The user stops making a model. False if it is made already: then it is saved. */
  public synchronized boolean cancel(File scan) {
    return getTodo(scan).equals(PROCESS) && giveUp(scan);
  }

  /** Saves what the marker says into Documents, then deletes the scan from app storage. Returns
   *  the saved model or dataset, or null: then the scan stays and can be saved again, or if its
   *  model is broken, the marker says to make it again. */
  public File save(File scan) {
    String name = scan.getName().substring(PREFIX.length()), todo = getTodo(scan);
    File saved = null;
    if (!todo.equals(DATASET)) {
      File model = new File(scan, getValue(scan));
      saved = new File(documents, name + getExtension(model));
      if (!saved.exists() && (saveModel(model, new File(getFrames(scan), "position.txt"), name) == null)) {
        if (!isComplete(model) && hasFrames(scan))
          mark(scan, PROCESS, "" + getAttempt(scan));
        return null;
      } //exists: the app was killed after this step
      if (todo.equals(SIMPLER_MODEL) && getFrames(scan).equals(scan)) {
        mark(scan, DATASET, ""); //the model is not saved twice
        todo = DATASET;
      }
    }
    if (todo.equals(DATASET)) {
      File dataset = new File(documents, name + Exporter.EXT_DATASET);
      TreeMap<String, File> files = new TreeMap<>();
      File[] all = scan.listFiles();
      if (all != null)
        for (File f : all)
          if (f.isFile() && !f.getName().endsWith(".bin") && !f.getName().startsWith(MARKER)) //.bin: mesh previews of the live scan
            files.put(f.getName(), f);
      if (!dataset.exists() && (!files.containsKey(FIRST_FRAME) || !publish(files, dataset)))
        return null;
      if (saved == null)
        saved = dataset;
    }
    return remove(scan) ? saved : null;
  }

  /** Saves a model with its textures as Documents/Parallax/name.obj (.ply). Null if it fails. */
  public File saveModel(File model, File position, String name) {
    File saved = new File(documents, name + getExtension(model));
    TreeMap<String, File> files = getModelFiles(model, saved.getName());
    if (position.exists())
      files.put(position.getName(), position);
    return isComplete(model) && publish(files, saved) ? saved : null;
  }

  /** Copies a model with its textures. */
  public static boolean copyModel(File model, File copy) {
    return isComplete(model) && copyAll(getModelFiles(model, copy.getName()), copy.getParentFile());
  }

  /** Deletes a scan from app storage. False if it is still there, complete. */
  public boolean remove(File scan) {
    File trash = new File(scan.getPath() + TRASH);
    IO.deleteRecursive(trash);
    if (!IO.rename(scan, trash))
      return false;
    IO.deleteRecursive(trash);
    return true;
  }

  /** Deletes what prepareLive() or a killed remove() left, and the copies of a killed save(). Can
   *  be called at any time: it waits until a running save is done. */
  public void sweep() {
    File[] files;
    synchronized (this) { //not the folder that export() is making
      files = root.listFiles();
    }
    if (files != null)
      for (File f : files)
        if (f.getName().endsWith(TRASH))
          IO.deleteRecursive(f);
    synchronized (saving) {
      files = documents.listFiles();
      if (files != null)
        for (File f : files)
          if (f.getName().startsWith(".") && f.getName().endsWith(SAVING))
            IO.deleteRecursive(f);
    }
  }

  private static TreeMap<String, File> getModelFiles(File model, String name) {
    TreeMap<String, File> files = new TreeMap<>();
    if (name.endsWith(Exporter.EXT_OBJ))
      for (String s : Exporter.getObjResources(model))
        if (new File(model.getParent(), s).exists())
          files.put(s, new File(model.getParent(), s));
    files.put(name, model);
    return files;
  }

  /** Copies the files into a hidden folder in Documents, which gets its real name when it is
   *  complete. What a killed copy leaves is deleted by sweep(). */
  private boolean publish(TreeMap<String, File> files, File target) {
    synchronized (saving) {
      File temp = new File(documents, "." + target.getName() + SAVING);
      IO.deleteRecursive(temp);
      if (!target.exists() && temp.mkdirs() && copyAll(files, temp) && isCopy(files, temp) && IO.rename(temp, target)) {
        Log.i(TAG, target + " saved");
        return true;
      }
      Log.e(TAG, "Saving " + target + " failed");
      IO.deleteRecursive(temp);
      return false;
    }
  }

  private static boolean isCopy(TreeMap<String, File> files, File dir) {
    String[] names = dir.list();
    if ((names == null) || (names.length != files.size()))
      return false;
    for (String s : files.keySet())
      if (!new File(dir, s).isFile() || (new File(dir, s).length() != files.get(s).length()))
        return false;
    return true;
  }

  private static boolean copyAll(TreeMap<String, File> files, File dir) {
    for (String s : files.keySet())
      if (!IO.copyFile(files.get(s), new File(dir, s)))
        return false;
    return true;
  }

  private static String getExtension(File model) {
    return model.getName().substring(model.getName().lastIndexOf('.'));
  }

  /** The time, as a name that is not used yet. */
  private String newName() {
    String time = new SimpleDateFormat(TIME, Locale.US).format(new Date()), name = time;
    for (int i = 2; isUsed(name); i++)
      name = time + "_" + i;
    return name;
  }

  private boolean isUsed(String name) {
    for (String ext : Exporter.FILE_EXT)
      if (new File(documents, name + ext).exists())
        return true;
    return new File(root, PREFIX + name).exists() || new File(root, PREFIX + name + TRASH).exists();
  }

  private static Properties read(File scan) {
    Properties marker = new Properties();
    try (FileInputStream in = new FileInputStream(new File(scan, MARKER))) {
      marker.load(in);
    } catch (IOException e) {
      //not marked yet
    }
    return marker;
  }

  private static boolean write(File scan, Properties marker) {
    File temp = new File(scan, MARKER + ".tmp");
    for (boolean again = true; again; again = freeReserve(scan)) {
      try (FileOutputStream out = new FileOutputStream(temp)) {
        IO.step();
        marker.store(out, null);
        IO.sync(out.getFD());
        out.close();
        if (IO.rename(temp, new File(scan, MARKER)))
          return true;
      } catch (Exception e) {
        Log.e(TAG, "Unable to mark " + scan, e);
      }
    }
    return false;
  }
}
