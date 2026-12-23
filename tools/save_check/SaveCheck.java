import com.lvonasek.arcore3dscanner.main.ScanStore;
import com.lvonasek.arcore3dscanner.ui.ScanImport;
import com.lvonasek.utils.IO;

import java.io.*;
import java.nio.file.*;
import java.util.*;

/**
 * Kills the saving of a scan at every step (each file written, renamed or deleted, each state
 * change), starts "the app" again and checks that the scan is in Documents, complete and exactly
 * once. The same with a storage that is full from a step on. See docs/TESTING.md.
 */
public class SaveCheck {
  static final int FRAMES = 3;

  /** The process is gone: passes every catch (Exception). */
  static class Killed extends Error {}

  enum Flow { MODEL, SIMPLER, LATER, CANCEL, FACE, EXPORT, EXPORT_SIMPLER }

  static File base, root, live, documents, source;
  static ScanStore store;
  static int steps, stopAt, runs, failures;
  static boolean full;
  static boolean marked;

  static void step() {
    if ((stopAt == 0) || (++steps < stopAt)) return;
    if (full) throw new IllegalStateException("storage full");
    stopAt = 0;
    throw new Killed();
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

  static void writeFrames(File dir) {
    dir.mkdirs();
    for (int i = 0; i < FRAMES; i++) {
      write(dir, "0000000" + i + ".jpg", "photo " + i);
      write(dir, "0000000" + i + ".pcl", "points " + i);
      write(dir, "0000000" + i + ".bin", "preview " + i);
    }
    write(dir, "position.txt", "1 2");
    write(dir, "state.txt", "" + FRAMES);
  }

  static void newProcess() {
    store = new ScanStore(root, live, documents);
  }

  /** What Main.processScan does. True if the process ends. */
  static void process(File scan, Flow flow) {
    File result = store.prepareResult(scan), model = new File(result, "123.obj");
    int attempt = store.getAttempt(scan);
    boolean simpler = (attempt > 1) || (flow == Flow.SIMPLER) || (flow == Flow.EXPORT_SIMPLER);
    if (flow == Flow.CANCEL) {
      write(result, "mesh.obj", "v 1 2 3");
      store.cancel(scan);
      return;
    }
    try {
      if (simpler) {
        model = new File(result, "mesh.obj");
        if (!ScanStore.copyModel(new File(store.getFrames(scan), "model.obj"), model))
          write(result, "mesh.obj", "v live");
      } else {
        write(result, "123.mtl", "newmtl 0\nmap_Kd 123_0.jpg");
        write(result, "123_0.jpg", "texture");
        write(result, "123.obj", "mtllib 123.mtl\nv 1 2 3\n");
      }
    } catch (IllegalStateException e) {
      model = new File(result, "none"); //storage full
    }
    if (!model.exists())
      store.giveUp(scan);
    else if (store.setModel(scan, model, simpler))
      store.save(scan);
  }

  /** What the user does: saves a scan (Main.save) or exports a dataset. */
  static void user(Flow flow) {
    if ((flow == Flow.EXPORT) || (flow == Flow.EXPORT_SIMPLER)) {
      marked = store.export(source);
      return;
    }
    if (flow == Flow.FACE) {
      File model = new File(store.prepareResult(live), "model.obj");
      write(model.getParentFile(), "model_face.jpg", "texture");
      write(model.getParentFile(), "model.mtl", "newmtl 0\nmap_Kd model_face.jpg");
      write(model.getParentFile(), "model.obj", "mtllib model.mtl\nv 1 2 3\n");
      marked = store.setModel(live, model, false);
      return;
    }
    marked = store.mark(live, flow == Flow.LATER ? ScanStore.DATASET : ScanStore.PROCESS, "0");
    if (!marked) return; //storage full: the scan stays open on the screen
    write(live, "live.obj", "v live");
    IO.rename(new File(live, "live.obj"), new File(live, "model.obj"));
    if (flow == Flow.LATER) {
      File scan = store.release();
      if (scan != null) store.save(scan);
    }
  }

  /** What FileManager does until nothing is left that it can do. */
  static void restart(Flow flow) {
    Set<String> notSaved = new HashSet<>();
    for (int i = 0; i < 20; i++) {
      newProcess();
      File scan = null;
      for (File f : store.unfinished())
        if ((scan == null) && !notSaved.contains(f.getName())) scan = f;
      if (scan == null) break;
      String todo = store.getTodo(scan);
      if (todo.equals(ScanStore.PROCESS)) {
        if (store.startAttempt(scan)) {
          process(scan, flow);
          continue;
        }
        if (!store.giveUp(scan)) notSaved.add(scan.getName());
      } else if (store.save(scan) == null)
        notSaved.add(scan.getName());
    }
    store.sweep();
    ScanImport.sweep(documents);
  }

  static String read(File f) {
    try {
      return new String(Files.readAllBytes(f.toPath()));
    } catch (IOException e) {
      return "";
    }
  }

  static boolean isDataset(File dir) {
    for (int i = 0; i < FRAMES; i++)
      if (!read(new File(dir, "0000000" + i + ".jpg")).equals("photo " + i) || !read(new File(dir, "0000000" + i + ".pcl")).equals("points " + i))
        return false;
    return read(new File(dir, "state.txt")).equals("" + FRAMES) && read(new File(dir, "position.txt")).equals("1 2");
  }

  /** Empty if every result that can be seen in Documents is complete, and there once. */
  static String look(boolean[] found) {
    int models = 0, datasets = 0;
    for (File f : documents.listFiles()) {
      if (f.getName().startsWith(".") || f.equals(source)) continue;
      if (f.getName().endsWith(".dataset")) {
        datasets++;
        if (!isDataset(f)) return "incomplete " + f.getName();
        if (new File(f, ".unsaved").exists() || new File(f, "result").exists() || new File(f, "00000000.bin").exists())
          return "too much in " + f.getName();
      } else {
        models++;
        String obj = read(new File(f, f.getName()));
        if (!obj.equals("v live") && !(obj.endsWith("v 1 2 3\n") && f.listFiles().length >= 3))
          return "incomplete " + f.getName() + " " + Arrays.toString(f.list());
        found[2] |= obj.equals("v live");
        if (!obj.equals("v live"))
          for (String s : new String[] {"123_0.jpg", "model_face.jpg"})
            if (new File(f, s).exists() && !read(new File(f, s)).equals("texture")) return "cut texture";
      }
    }
    found[0] = models == 1;
    found[1] = datasets == 1;
    if ((models > 1) || (datasets > 1)) return "saved twice";
    return isDataset(source) ? "" : "the exported dataset was changed";
  }

  static void delete(File f) {
    File[] children = f.listFiles();
    if (children != null) for (File c : children) delete(c);
    f.delete();
  }

  /** One scan with an interruption at step first and, in the next start, at step second.
   *  Returns the number of steps before the first interruption took place, 0 if it did not. */
  static int run(Flow flow, boolean storageFull, int first, int second) throws IOException {
    delete(base);
    root.mkdirs();
    documents.mkdirs();
    full = storageFull;
    stopAt = steps = 0;
    marked = false;
    writeFrames(source);
    writeFrames(live);
    newProcess();
    boolean export = (flow == Flow.EXPORT) || (flow == Flow.EXPORT_SIMPLER), hit = false;
    String error = "";
    boolean[] found = new boolean[3];
    for (int life = 0; life < 3; life++) {
      steps = 0;
      stopAt = life == 0 ? first : life == 1 ? second : 0;
      try {
        if (life == 0) user(flow);
        restart(flow);
      } catch (Killed e) {
        marked |= store.isUnfinished(live) || !store.unfinished().isEmpty();
        hit |= life == 0;
      } catch (IllegalStateException e) {
        hit |= life == 0; //"native" code hit the full storage
      }
      hit |= full && (life == 0) && (steps >= first);
      stopAt = 0;
      if (error.isEmpty()) error = look(found);
      //nothing lost: the frames are complete somewhere, or the good model is saved
      boolean safe = isDataset(live) || (found[0] && !found[2]) || found[1];
      for (File f : root.listFiles()) safe |= isDataset(f);
      if (flow == Flow.FACE) safe = true;
      if (error.isEmpty() && !export && !safe) error = "the scan is lost";
    }
    if (error.isEmpty() && marked) {
      boolean good = found[0] && !found[2];
      if (export || (flow == Flow.FACE)) {
        if (!found[0] && !storageFull && (second == 0)) error = "no model";
        if (found[1]) error = "a second dataset";
      } else if ((flow == Flow.LATER) || (flow == Flow.CANCEL)) {
        if (found[0] || !found[1]) error = "not saved as a dataset";
      } else if (!(good && !found[1]) && !found[1])
        error = "a simpler model without the scan";
      if (!export && live.exists()) error = "the scan is still in the live folder";
    }
    if (error.isEmpty()) {
      for (File f : root.listFiles()) if (!f.equals(live)) error = "left in the app: " + f.getName();
      for (File f : documents.listFiles()) if (f.getName().startsWith(".")) error = "left in Documents: " + f.getName();
    }
    runs++;
    if (!error.isEmpty()) {
      failures++;
      System.out.println("FAIL " + flow + (full ? " full" : " killed") + " at " + first + ", " + second + ": " + error);
    }
    return hit ? first : 0;
  }

  public static void main(String[] args) throws Exception {
    base = Files.createTempDirectory("savecheck").toFile();
    root = new File(base, "files");
    live = new File(root, "dataset");
    documents = new File(base, "documents");
    source = new File(documents, "old.dataset");
    IO.onStep = SaveCheck::step;
    PrintStream errors = System.err;
    System.setErr(new PrintStream(new ByteArrayOutputStream())); //IO prints the stack of every forced failure
    Random random = new Random(1);
    for (Flow flow : Flow.values())
      for (boolean storageFull : new boolean[] {false, true}) {
        int count = 0;
        while (run(flow, storageFull, count + 1, 0) > 0) count++;
        for (int i = 0; i < 100; i++)
          run(flow, storageFull, 1 + random.nextInt(count), 1 + random.nextInt(count));
        System.out.println(flow + (storageFull ? ", storage full" : ", killed") + " from each of " + count + " steps, and 100 times twice");
      }
    System.setErr(errors);
    delete(base);
    System.out.println(runs + " runs, " + failures + " failures");
    System.exit(failures == 0 ? 0 : 1);
  }
}
