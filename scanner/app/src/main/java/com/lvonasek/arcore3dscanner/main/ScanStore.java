package com.lvonasek.arcore3dscanner.main;

import android.util.Log;

import com.lvonasek.arcore3dscanner.ui.ScanImport;
import com.lvonasek.utils.IO;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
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

  private static final int MAX_ATTEMPTS = 3;
  private static final String FIRST_FRAME = "00000000.jpg";
  private static final String MARKER = ".unsaved";
  private static final String PREFIX = "unsaved_";
  private static final String RESULT = "result";
  private static final String SOURCE = "source";
  private static final String TAG = "arcore_app";
  private static final String TRASH = ".deleted";

  private final File root, live, documents;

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

  /** What is left to do for this scan. */
  public String getTodo(File scan) {
    Properties marker = read(scan);
    for (String todo : new String[] {PROCESS, MODEL, SIMPLER_MODEL})
      if (marker.containsKey(todo))
        return todo;
    return DATASET;
  }

  /** The folder with the frames: the scan itself, or the dataset that is exported. */
  public File getFrames(File scan) {
    String source = read(scan).getProperty(SOURCE);
    return source == null ? scan : new File(source);
  }

  public int getAttempt(File scan) {
    return Integer.parseInt(read(scan).getProperty(PROCESS, "0"));
  }

  /** Sets what is left to do. False if that could not be written (storage full): nothing changed. */
  public synchronized boolean mark(File scan, String todo, String value) {
    Properties marker = new Properties();
    String source = read(scan).getProperty(SOURCE);
    if (source != null)
      marker.setProperty(SOURCE, source);
    marker.setProperty(todo, value);
    return write(scan, marker);
  }

  /** Empties the folder a scan is recorded into (sweep() deletes the files). False if it still
   *  holds an unfinished scan. */
  public synchronized boolean prepareLive() {
    if (isUnfinished(live) && (release() == null))
      return false;
    if (!IO.rename(live, new File(live.getPath() + TRASH)))
      remove(live);
    return live.mkdirs() || live.isDirectory();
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

  /** The model is made. */
  public boolean setModel(File scan, File model, boolean simpler) {
    return mark(scan, simpler ? SIMPLER_MODEL : MODEL, RESULT + "/" + model.getName());
  }

  /** Makes no model (any more): the scan is saved as a dataset instead, if there is anything to
   *  save that is not in Documents already. False if the storage is full. */
  public synchronized boolean giveUp(File scan) {
    if (getFrames(scan).equals(scan) && new File(scan, FIRST_FRAME).exists())
      return mark(scan, DATASET, "");
    remove(scan);
    return true;
  }

  /** The user stops making a model. False if it is made already: then it is saved. */
  public synchronized boolean cancel(File scan) {
    return getTodo(scan).equals(PROCESS) && giveUp(scan);
  }

  /** Saves what the marker says into Documents, then deletes the scan from app storage. Returns
   *  the saved model or dataset, or null: then the scan stays as it is and can be saved again. */
  public File save(File scan) {
    String name = scan.getName().substring(PREFIX.length()), todo = getTodo(scan);
    boolean ownFrames = getFrames(scan).equals(scan);
    File saved = null;
    if (!todo.equals(DATASET)) {
      saved = saveModel(new File(scan, read(scan).getProperty(todo)), new File(getFrames(scan), "position.txt"), name);
      if (saved == null)
        return null;
    }
    if (todo.equals(DATASET) || (todo.equals(SIMPLER_MODEL) && ownFrames)) {
      TreeMap<String, File> files = new TreeMap<>();
      File[] all = scan.listFiles();
      if (all != null)
        for (File f : all)
          if (f.isFile() && !f.getName().endsWith(".bin") && !f.getName().startsWith(MARKER)) //.bin: mesh previews of the live scan
            files.put(f.getName(), f);
      File dataset = publish(files, name + Exporter.EXT_DATASET);
      if (dataset == null)
        return null;
      if (saved == null)
        saved = dataset;
    }
    remove(scan);
    return saved;
  }

  /** Saves a model with its textures as Documents/Parallax/name.obj (.ply). Null if it fails. */
  public File saveModel(File model, File position, String name) {
    name += model.getName().substring(model.getName().lastIndexOf('.'));
    TreeMap<String, File> files = getModelFiles(model, name);
    if (position.exists())
      files.put(position.getName(), position);
    return publish(files, name);
  }

  /** Copies a model with its textures. */
  public static boolean copyModel(File model, File copy) {
    return copyAll(getModelFiles(model, copy.getName()), copy.getParentFile());
  }

  /** Deletes a scan from app storage. */
  public void remove(File scan) {
    File trash = new File(scan.getPath() + TRASH);
    IO.deleteRecursive(trash);
    IO.deleteRecursive(IO.rename(scan, trash) ? trash : scan);
  }

  /** Deletes what prepareLive() or a killed remove() left. */
  public void sweep() {
    File[] files = root.listFiles();
    if (files != null)
      for (File f : files)
        if (f.getName().endsWith(TRASH))
          IO.deleteRecursive(f);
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
   *  complete. What a killed copy leaves is deleted by ScanImport.sweep. */
  private File publish(TreeMap<String, File> files, String name) {
    File target = new File(documents, name);
    if (target.exists())
      return target; //the app was killed after this step (newName gives a name only once)
    File temp = new File(documents, "." + name + ScanImport.TEMP_SUFFIX);
    IO.deleteRecursive(temp);
    if (temp.mkdirs() && copyAll(files, temp) && IO.rename(temp, target)) {
      Log.i(TAG, target + " saved");
      return target;
    }
    Log.e(TAG, "Saving " + target + " failed");
    IO.deleteRecursive(temp);
    return null;
  }

  private static boolean copyAll(TreeMap<String, File> files, File dir) {
    for (String s : files.keySet())
      if (!IO.copyFile(files.get(s), new File(dir, s)))
        return false;
    return true;
  }

  /** The time, as a name that is not used yet. */
  private String newName() {
    String time = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date()), name = time;
    for (int i = 2; isUsed(name); i++)
      name = time + "_" + i;
    return name;
  }

  private boolean isUsed(String name) {
    for (String ext : Exporter.FILE_EXT)
      if (new File(documents, name + ext).exists())
        return true;
    return new File(root, PREFIX + name).exists();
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
    try (FileOutputStream out = new FileOutputStream(temp)) {
      IO.step();
      marker.store(out, null);
      out.getFD().sync();
    } catch (Exception e) {
      Log.e(TAG, "Unable to mark " + scan, e);
      return false;
    }
    return IO.rename(temp, new File(scan, MARKER));
  }
}
