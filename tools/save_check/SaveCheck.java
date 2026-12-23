import com.lvonasek.arcore3dscanner.main.OldScans;
import com.lvonasek.arcore3dscanner.main.ScanStore;
import com.lvonasek.arcore3dscanner.ui.ScanImport;
import com.lvonasek.utils.IO;

import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.*;

/**
 * Interrupts the saving of a scan at every step (each file written, renamed or deleted, each state
 * change), starts "the app" again and checks that the scan is in Documents, complete and exactly
 * once. The interruptions: the app is killed (up to 8 times in a row), the storage is full from a
 * step on, or an import and a cleanup run at that moment. See docs/TESTING.md.
 */
public class SaveCheck {
  /** The process is gone: passes every catch (Exception). */
  static class Killed extends Error {}

  enum Flow {
    MODEL, SIMPLER, LATER, CANCEL, FACE, EXPORT, EXPORT_SIMPLER,
    TWO,                                                     //a second scan while the first one waits
    NO_TEXTURE, EMPTY, LOST_TEXTURE, CUT_MODEL,              //a result that is not complete, at once or later
    //left by the version before ScanStore: a live scan that is saved, being saved, being processed;
    OLD_SAVED, OLD_SAVING, OLD_PROCESSING,
    //a dataset (of an unsaved_ folder, of the live scan) or a model that is being moved to Documents
    OLD_DATASET, OLD_LATER, OLD_MODEL, OLD_SIMPLER, OLD_UNSAVED_MODEL, OLD_FACE
  }
  enum Mode { KILLED, FULL, BUSY }

  static final int FRAMES = 3;
  static final String PHOTO = new String(new char[66000]).replace('\0', '.');
  static final ThreadLocal<SaveCheck> current = new ThreadLocal<>();

  final Flow flow;
  final Mode mode;
  final File base, root, live, documents, source, importFrom;
  final List<String> failures = new ArrayList<>();
  ScanStore store;
  int steps, stopAt, freeSteps, runs, found, oldMoved;
  boolean marked, damaged, oldDone, full, reserved;
  Thread busy;

  SaveCheck(Flow flow, Mode mode) throws IOException {
    this.flow = flow;
    this.mode = mode;
    base = Files.createTempDirectory("savecheck").toFile();
    root = new File(base, "files");
    live = new File(root, "dataset");
    documents = new File(base, "documents");
    source = new File(documents, "old.dataset");
    importFrom = new File(base, "import");
  }

  boolean is(Flow... flows) {
    return Arrays.asList(flows).contains(flow);
  }

  void step() {
    if ((stopAt == 0) || (++steps < stopAt) || (busy != null)) return;
    if (mode == Mode.FULL) {
      //deleting always works
      if (StackWalker.getInstance().walk(s -> s.anyMatch(f -> f.getMethodName().equals("deleteRecursive")))) return;
      if (!full) reserved = hasReserve();
      full = true;
      //the space that was reserved is enough for a marker, or for the model of a face
      if (reserved && !hasReserve() && (freeSteps-- > 0)) return;
      throw new IllegalStateException("storage full");
    }
    stopAt = 0;
    if (mode == Mode.KILLED) throw new Killed();
    ScanStore same = store;
    busy = new Thread(() -> { //the list is shown again, and an import runs
      ScanImport.sweep(documents);
      new ScanImport(new Folder(), documents, new ScanImport.Listener() {
        public void progress(ScanImport state, String name) {}
        public boolean isCancelled() { return false; }
      }).run(importFrom.getPath());
      same.sweep(); //last: it waits until a running save is done
    });
    busy.start();
    while (busy.isAlive() && (busy.getState() != Thread.State.BLOCKED)) Thread.yield();
  }

  boolean hasReserve() {
    if (new File(live, ".unsaved.reserve").exists()) return true;
    for (File f : list(root)) if (new File(f, ".unsaved.reserve").exists()) return true;
    return false;
  }

  static class Folder implements ScanImport.Source {
    public List<ScanImport.Entry> list(String dir) {
      List<ScanImport.Entry> output = new ArrayList<>();
      for (File f : SaveCheck.list(new File(dir))) output.add(new ScanImport.Entry(f.getPath(), f.getName(), f.isDirectory()));
      return output;
    }
    public InputStream open(String file) throws IOException { return new FileInputStream(file); }
  }

  static File[] list(File dir) {
    File[] files = dir.listFiles();
    if (files == null) return new File[0];
    Arrays.sort(files);
    return files;
  }

  /** A file written by the native code or the camera. */
  static void write(File dir, String name, String text) {
    IO.step();
    try (Writer w = new FileWriter(new File(dir, name))) {
      w.write(text, 0, text.length() / 2);
      w.flush();
      IO.step();
      w.write(text, text.length() / 2, text.length() - text.length() / 2);
    } catch (IOException e) {
      throw new UncheckedIOException(e);
    }
  }

  static void writeFrames(File dir, String id) {
    dir.mkdirs();
    for (int i = 0; i < FRAMES; i++) {
      write(dir, "0000000" + i + ".jpg", id + " " + i + PHOTO);
      write(dir, "0000000" + i + ".pcl", "points " + i);
      write(dir, "0000000" + i + ".bin", "preview " + i);
    }
    write(dir, "position.txt", "1 2");
    write(dir, "state.txt", "" + FRAMES);
  }

  static void writeModel(File dir, String name, String id) {
    write(dir, name + ".mtl", "newmtl 0\nmap_Kd " + name + "_0.jpg");
    write(dir, name + "_0.jpg", "texture");
    write(dir, name + ".obj", "mtllib " + name + ".mtl\nv 1 2 3\n#" + id);
  }

  String getId(File frames) {
    return read(new File(frames, "00000000.jpg")).split(" ")[0];
  }

  /** What Main.processScan does. */
  void process(File scan) {
    File result = store.prepareResult(scan), model = new File(result, "123.obj");
    String id = getId(store.getFrames(scan));
    boolean simpler = (store.getAttempt(scan) > 1) || is(Flow.SIMPLER, Flow.EXPORT_SIMPLER);
    if (flow == Flow.CANCEL) {
      write(result, "mesh.obj", "v 1 2 3");
      store.cancel(scan);
      return;
    }
    try {
      if (simpler) {
        model = new File(result, "mesh.obj");
        if (!ScanStore.copyModel(new File(store.getFrames(scan), "model.obj"), model))
          write(result, "mesh.obj", "v live\n#" + id);
      } else
        writeModel(result, "123", id);
      if (flow == Flow.NO_TEXTURE) new File(result, "123_0.jpg").delete();
      if (flow == Flow.EMPTY) write(result, model.getName(), "");
    } catch (IllegalStateException e) {
      model = new File(result, "none"); //storage full
    }
    if (!model.exists())
      store.giveUp(scan);
    else if (store.setModel(scan, model, simpler)) {
      if (!damaged && is(Flow.LOST_TEXTURE, Flow.CUT_MODEL)) {
        damaged = true;
        if (flow == Flow.LOST_TEXTURE) new File(result, "123_0.jpg").delete();
        else truncate(model);
      }
      store.save(scan);
    }
  }

  static void truncate(File f) {
    try {
      new FileOutputStream(f).close();
    } catch (IOException e) {
      throw new UncheckedIOException(e);
    }
  }

  /** What the user does: saves a scan (Main.save) or exports a dataset. */
  void user(String id) {
    if (is(Flow.EXPORT, Flow.EXPORT_SIMPLER)) {
      marked = store.export(source);
      return;
    }
    if (flow == Flow.FACE) {
      do {
        File model = new File(store.prepareResult(live), "model.obj");
        try {
          writeModel(model.getParentFile(), "model", id);
          marked = store.setModel(live, model, false);
        } catch (IllegalStateException e) {
          //storage full
        }
      } while (!marked && ScanStore.freeReserve(live));
      return;
    }
    marked = store.mark(live, flow == Flow.LATER ? ScanStore.DATASET : ScanStore.PROCESS, "0");
    if (!marked) return; //the scan stays open on the screen
    try {
      write(live, "live.obj", "v live\n#" + id);
      IO.rename(new File(live, "live.obj"), new File(live, "model.obj"));
    } catch (IllegalStateException e) {
      IO.deleteRecursive(new File(live, "live.obj"));
    }
    if (flow == Flow.LATER) {
      File scan = store.release();
      if (scan != null) store.save(scan);
    }
  }

  /** The old version moves files one by one (IO.move): copies all, then deletes the originals. Stops after
   *  oldMoved steps. */
  void oldMove(File from, List<String> names, File to, List<String> newNames, boolean each) {
    to.mkdirs();
    int step = 0;
    try {
      for (int phase = 0; phase < 2; phase++)
        for (int i = 0; i < names.size(); i++) {
          File f = new File(from, names.get(i)), copy = new File(to, newNames.get(i));
          if (phase == 0) {
            byte[] data = Files.readAllBytes(f.toPath());
            for (int size : new int[] {0, 1 << 16, data.length})
              if (size <= data.length) {
                if (step++ == oldMoved) return;
                Files.write(copy.toPath(), Arrays.copyOf(data, size));
              }
          }
          if (each || (phase == 1)) {
            if (step++ == oldMoved) return;
            f.delete();
          }
          if (each && (i == names.size() - 1)) return;
        }
      from.delete();
    } catch (IOException e) {
      throw new UncheckedIOException(e);
    }
  }

  void oldLeftovers() {
    writeFrames(live, "scan");
    for (File f : list(live)) if (f.getName().endsWith(".bin")) f.delete();
    File unsaved = new File(root, "unsaved_20261201_100000"), scan = is(Flow.OLD_DATASET, Flow.OLD_UNSAVED_MODEL) ? unsaved : live;
    if (scan == unsaved) live.renameTo(unsaved);
    write(scan, "model.obj", flow == Flow.OLD_SAVING ? "v" : "v live\n#scan");
    if (is(Flow.OLD_DATASET, Flow.OLD_LATER)) {
      List<String> names = Arrays.asList(scan.list());
      Collections.sort(names);
      oldMove(scan, names, new File(documents, "20261201_1000" + (oldMoved % 2) + "0.dataset"), names, false);
    }
    if (is(Flow.OLD_MODEL, Flow.OLD_SIMPLER, Flow.OLD_UNSAVED_MODEL, Flow.OLD_FACE)) {
      writeModel(scan, "123", "scan");
      if (scan == unsaved) write(scan, ".unsaved", "model:123.obj");
      List<String> names = Arrays.asList("123.mtl", "123_0.jpg", "123.obj");
      oldMove(scan, names, documents, Arrays.asList("123.mtl", "123_0.jpg", "20261201_100000.obj"), true);
      if (flow == Flow.OLD_FACE) for (File f : list(live)) if (f.getName().startsWith("0000")) f.delete();
    }
    write(documents, ".mine.obj.replaced", "mine");
    write(documents, ".new.obj.replaced", "old");
    write(documents, "new.obj", "v 1 2 3\n#new");
  }

  boolean pickUpOld() {
    int running = is(Flow.OLD_SAVED) ? -2 : is(Flow.OLD_SAVING, Flow.OLD_LATER) ? 2 : is(Flow.OLD_PROCESSING) ? 1 :
            is(Flow.OLD_MODEL, Flow.OLD_SIMPLER, Flow.OLD_FACE) ? -1 : 0;
    return OldScans.pickUp(store, running, new File(live, "123.obj").getPath(), live.getPath(),
            running == -1 ? "20261201_100000" : "", flow == Flow.OLD_SIMPLER, flow == Flow.OLD_LATER);
  }

  boolean isOld() {
    return flow.name().startsWith("OLD_");
  }

  /** What FileManager does until nothing is left that it can do. */
  void restart() {
    Set<String> notSaved = new HashSet<>();
    if (mode != Mode.BUSY) store = new ScanStore(root, live, documents);
    if (isOld() && !oldDone) oldDone = pickUpOld();
    for (int i = 0; i < 20; i++) {
      if (mode != Mode.BUSY) store = new ScanStore(root, live, documents);
      File scan = null;
      for (File f : store.unfinished())
        if ((scan == null) && !notSaved.contains(f.getName())) scan = f;
      if (scan == null) break;
      if (store.getTodo(scan).equals(ScanStore.PROCESS)) {
        if (store.startAttempt(scan)) {
          process(scan);
          continue;
        }
        if (!store.giveUp(scan)) notSaved.add(scan.getName());
      } else if ((store.save(scan) == null) && !store.getTodo(scan).equals(ScanStore.PROCESS))
        notSaved.add(scan.getName());
    }
    store.sweep();
    if (busy == null) ScanImport.sweep(documents); //FileManager: not while an import runs
    for (File f : list(documents)) //Exporter.makeStructure
      if (f.isFile() && f.getName().endsWith(".obj")) {
        File temp = new File(documents, "temp");
        temp.mkdirs();
        for (String s : new String[] {"123.mtl", "123_0.jpg", f.getName()})
          if (new File(documents, s).exists() && (read(f).contains("mtllib") || s.endsWith(".obj"))) new File(documents, s).renameTo(new File(temp, s));
        temp.renameTo(f);
      }
  }

  static String read(File f) {
    try {
      return new String(Files.readAllBytes(f.toPath()));
    } catch (IOException e) {
      return "";
    }
  }

  static boolean isDataset(File dir, String id) {
    for (int i = 0; i < FRAMES; i++)
      if (!read(new File(dir, "0000000" + i + ".jpg")).equals(id + " " + i + PHOTO) || !read(new File(dir, "0000000" + i + ".pcl")).equals("points " + i))
        return false;
    return read(new File(dir, "state.txt")).equals("" + FRAMES) && read(new File(dir, "position.txt")).equals("1 2");
  }

  /** What is in Documents of this scan: "", or "good" or "simple" for its model and "dataset", or an error. */
  String look(String id) {
    String model = "", dataset = "";
    for (File f : list(documents)) {
      if (f.getName().startsWith(".") || f.equals(source) || f.getName().startsWith("mine.") || f.getName().startsWith("new.") || f.getName().startsWith("import.")) continue;
      if (f.getName().endsWith(".dataset")) {
        String other = getId(f);
        if (!isDataset(f, other)) return "error: incomplete " + f.getName();
        for (String s : f.list()) if (s.startsWith(".unsaved") || s.equals("result") || s.endsWith(".bin") || s.endsWith(".part")) return "error: " + s + " in " + f.getName();
        if (other.equals(id) && !dataset.isEmpty()) return "error: two datasets";
        if (other.equals(id)) dataset = "dataset";
      } else if (f.isDirectory()) {
        String obj = read(new File(f, f.getName()));
        boolean good = obj.startsWith("mtllib");
        if (!obj.contains("#") || (good && !read(new File(f, obj.startsWith("mtllib 123") ? "123_0.jpg" : "model_0.jpg")).equals("texture")))
          return "error: incomplete " + f.getName() + " " + Arrays.toString(f.list());
        if (obj.endsWith("#" + id) && !model.isEmpty()) return "error: two models";
        if (obj.endsWith("#" + id)) model = good ? "good" : "simple";
      }
    }
    if (!isDataset(source, "source") || (source.list().length != FRAMES * 3 + 2)) return "error: the exported dataset was changed";
    return (model + " " + dataset).trim();
  }

  static void delete(File f) {
    File[] children = f.listFiles();
    if (children != null) for (File c : children) delete(c);
    f.delete();
  }

  /** The app is started stops.length + 2 times, and interrupted at these steps. False if the first
   *  one did not happen any more. */
  boolean run(int... stops) {
    delete(root);
    for (File f : list(documents)) if (!f.equals(source)) delete(f);
    root.mkdirs();
    documents.mkdirs();
    importFrom.mkdirs();
    stopAt = steps = 0;
    freeSteps = 12;
    marked = damaged = oldDone = full = false;
    busy = null;
    String id = is(Flow.EXPORT, Flow.EXPORT_SIMPLER) ? "source" : "scan", error = "";
    if (runs == 0) { //an export must not change it, so it stays
      writeFrames(source, "source");
      write(importFrom, "import.ply", PHOTO);
    }
    store = new ScanStore(root, live, documents);
    if (isOld()) oldLeftovers();
    else {
      store.prepareLive();
      if (flow != Flow.FACE) writeFrames(live, id);
    }
    boolean hit = false, second = false;
    for (int life = 0; life < stops.length + 2; life++) {
      steps = 0;
      full = false;
      stopAt = life < stops.length ? stops[life] : 0;
      try {
        if (!isOld() && (life == 0)) user(id);
        if ((flow == Flow.TWO) && marked && !second) {
          int at = stopAt;
          stopAt = 0;
          if (store.prepareLive()) {
            writeFrames(live, "second");
            stopAt = at;
            second = store.mark(live, ScanStore.PROCESS, "0");
          }
          stopAt = at;
        }
        restart();
      } catch (Killed e) {
        marked |= store.isUnfinished(live) || !store.unfinished().isEmpty();
      } catch (IllegalStateException e) {
        //storage full
      }
      if (life == 0) hit = (mode == Mode.FULL) ? steps >= stops[0] : (mode == Mode.BUSY) ? (busy != null) : (stopAt == 0);
      stopAt = 0;
      freeSteps = 12;
      String result = look(id);
      if (error.isEmpty() && result.startsWith("error") && (!isOld() || oldDone)) error = result;
      //nothing lost: the good model is saved, or the dataset, or all is still in the app
      boolean safe = result.contains("good") || result.contains("dataset") || (flow == Flow.FACE);
      for (File f : list(root)) safe |= isDataset(f, id);
      if (isOld() && !safe) safe = (life < stops.length) || (flow == Flow.OLD_FACE); //files in both places until it is picked up
      if (error.isEmpty() && !id.equals("source") && !safe) error = "the scan is lost";
    }
    try {
      if (busy != null) busy.join();
    } catch (InterruptedException e) {
      error = "interrupted";
    }
    String result = look(id);
    if (error.isEmpty() && isOld() && !oldDone) error = "not picked up";
    if (error.isEmpty() && (mode != Mode.KILLED) && !marked && !isOld() && !id.equals("source")) error = "not marked in spite of the reserve";
    if (error.isEmpty() && (marked || isOld())) {
      boolean undisturbed = (mode == Mode.BUSY) || (stops.length == 1);
      if (is(Flow.FACE, Flow.OLD_FACE)) {
        if (!result.equals("good")) error = "face: " + result;
      } else if (id.equals("source")) {
        if (result.contains("dataset") || (undisturbed && (mode != Mode.FULL) && result.isEmpty())) error = "export: " + result;
      } else if (is(Flow.LATER, Flow.CANCEL, Flow.OLD_LATER, Flow.OLD_DATASET)) {
        if (!result.equals("dataset")) error = "not only a dataset: " + result;
      } else if (is(Flow.OLD_SIMPLER, Flow.NO_TEXTURE, Flow.EMPTY, Flow.SIMPLER, Flow.LOST_TEXTURE, Flow.CUT_MODEL)) {
        if (!result.contains("dataset") && !(damaged && result.equals("good"))) error = "no dataset: " + result;
      } else if (!result.equals("good") && !result.contains("dataset"))
        error = "neither a good model nor the dataset: " + result;
      if (second && !look("second").equals("good") && !look("second").contains("dataset")) error = "second scan: " + look("second");
    }
    if (error.isEmpty() && (mode == Mode.BUSY) && !hit) runs--;
    if (error.isEmpty() && (busy != null) && !read(new File(documents, "import.ply/import.ply")).equals(PHOTO)) error = "import";
    if (error.isEmpty() && isOld() && (!read(new File(documents, "mine.obj/mine.obj")).equals("mine") || !read(new File(documents, "new.obj/new.obj")).endsWith("#new")))
      error = "a file set aside is lost";
    if (error.isEmpty()) {
      for (File f : list(root)) if (!f.equals(live)) error = "left in the app: " + f.getName() + " " + Arrays.toString(f.list()) + " " + read(new File(f, ".unsaved")).replace('\n', ' ');
      if ((marked || isOld()) && !id.equals("source") && live.exists()) error = "still in the live folder";
      for (File f : list(documents)) if (f.getName().startsWith(".") || (f.isFile())) error = "left in Documents: " + f.getName();
    }
    runs++;
    if (!error.isEmpty()) failures.add(flow + " " + mode + " at " + Arrays.toString(stops) + (isOld() ? ", moved " + oldMoved : "") + ": " + error);
    return hit;
  }

  SaveCheck call() {
    current.set(this);
    Random random = new Random(1);
    boolean moves = is(Flow.OLD_DATASET, Flow.OLD_LATER, Flow.OLD_MODEL, Flow.OLD_SIMPLER, Flow.OLD_UNSAVED_MODEL, Flow.OLD_FACE);
    int last = !moves ? 0 : is(Flow.OLD_DATASET, Flow.OLD_LATER) ? 33 : 9;
    for (oldMoved = 0; oldMoved <= last; oldMoved++) {
      int count = 0;
      if (last > 9) { //the full set of steps for a few of them, for the others some
        for (int i = 0; i < 3; i++) run(1 + random.nextInt(30));
        if (oldMoved % 11 != 5) continue;
      }
      if (moves && (mode != Mode.KILLED) && (oldMoved % 3 != 1)) { //some steps only
        for (int i = 0; i < 3; i++) run(1 + random.nextInt(30));
        continue;
      }
      while (run(count + 1)) count++;
      if (mode != Mode.BUSY)
        for (int i = 0; i < (moves ? 3 : 40); i++) {
          int[] stops = new int[2 + random.nextInt(7)];
          for (int j = 0; j < stops.length; j++) stops[j] = 1 + random.nextInt(count);
          run(stops);
        }
      found = Math.max(found, count);
    }
    delete(base);
    return this;
  }

  /** What can't be reached by an interruption. */
  static void single() throws IOException {
    SaveCheck c = new SaveCheck(Flow.LATER, Mode.KILLED);
    c.run(1000);
    c.live.mkdirs();
    writeFrames(c.live, "scan");
    c.store.mark(c.live, ScanStore.DATASET, "");
    File scan = c.store.release(), unreadable = new File(scan.getPath()) {
      @Override public File[] listFiles() { return null; }
    };
    if ((c.store.save(unreadable) != null) || !isDataset(scan, "scan")) throw new IllegalStateException("unreadable folder");
    new File(scan, "00000000.jpg").delete();
    if ((c.store.save(scan) != null) || !scan.exists()) throw new IllegalStateException("dataset without its first frame");
    //the simpler model is saved, its dataset is not: only the dataset is left to do
    writeFrames(scan, "scan");
    writeModel(c.store.prepareResult(scan), "123", "scan");
    c.store.setModel(scan, new File(scan, "result/123.obj"), true);
    new File(scan, "00000000.jpg").delete();
    if ((c.store.save(scan) != null) || !c.look("scan").startsWith("good") || !c.store.getTodo(scan).equals(ScanStore.DATASET))
      throw new IllegalStateException("the simpler model would be saved twice");
    delete(c.base);
  }

  public static void main(String[] args) throws Exception {
    long time = System.currentTimeMillis();
    IO.onStep = () -> {
      if (current.get() != null) current.get().step();
    };
    System.setErr(new PrintStream(new ByteArrayOutputStream()) { //IO prints the stack of every forced failure
      @Override public void write(byte[] b, int off, int len) {}
      @Override public void write(int b) {}
    });
    try {
      single();
    } catch (IllegalStateException e) {
      System.out.println("  FAIL " + e.getMessage());
      System.exit(1);
    }
    ExecutorService pool = Executors.newFixedThreadPool(4 * Runtime.getRuntime().availableProcessors());
    List<Future<SaveCheck>> jobs = new ArrayList<>();
    for (Flow flow : Flow.values())
      for (Mode mode : Mode.values()) {
        SaveCheck check = new SaveCheck(flow, mode);
        jobs.add(pool.submit(check::call));
      }
    int runs = 0, failures = 0;
    for (Future<SaveCheck> job : jobs) {
      SaveCheck check = job.get();
      System.out.println(check.flow + " " + check.mode + ": " + check.found + " steps, " + check.runs + " runs");
      for (String s : check.failures.subList(0, Math.min(5, check.failures.size()))) System.out.println("  FAIL " + s);
      runs += check.runs;
      failures += check.failures.size();
    }
    pool.shutdown();
    System.out.println(runs + " runs, " + failures + " failures, " + (System.currentTimeMillis() - time) / 1000 + " s");
    System.exit(failures == 0 ? 0 : 1);
  }
}
