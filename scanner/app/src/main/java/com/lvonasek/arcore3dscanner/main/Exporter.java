package com.lvonasek.arcore3dscanner.main;

import android.util.Log;

import com.lvonasek.arcore3dscanner.ui.AbstractActivity;
import com.lvonasek.utils.IO;

import java.io.File;
import java.io.FileInputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.Scanner;

public class Exporter
{
  public static final String[] FILE_EXT = {".dataset", ".obj", ".ply"};
  public static final String EXT_DATASET = FILE_EXT[0];
  public static final String EXT_OBJ = FILE_EXT[1];
  public static final String EXT_PLY = FILE_EXT[2];
  /** glTF binary export of an OBJ model, kept inside the model's folder (not a model type). */
  public static final String EXT_GLB = ".glb";

  public static final int EXPORT_TYPE_FLOORPLAN = -100;
  public static final int EXPORT_TYPE_POINTCLOUD = -200;

  public static String compressModel(File model2share) {
    ArrayList<String> filesToZip = new ArrayList<>();
    boolean objModel = model2share.getName().endsWith(EXT_OBJ);
    for (String s : model2share.list()) {
      File f = new File(model2share, s);
      if (f.isDirectory()) {
        continue;
      }
      //an export that was interrupted (MeshFormats writes name.tmp and renames it)
      if (s.endsWith(".tmp")) {
        if (f.delete())
          Log.d(AbstractActivity.TAG, "Stale " + f + " deleted");
        continue;
      }
      //the .glb/.ply exports of an OBJ model are shared on their own, not in its zip
      if (objModel && (s.endsWith(EXT_GLB) || s.endsWith(EXT_PLY))) {
        continue;
      }
      filesToZip.add(f.getAbsolutePath());
    }

    File zipFile = new File(AbstractActivity.getTempPath(), "upload.scan.zip");
    if (zipFile.exists())
      zipFile.delete();
    String zipOutput = zipFile.getAbsolutePath();
    try {
      IO.zip(filesToZip, zipOutput);
    } catch (Exception e) {
      e.printStackTrace();
    }
    return zipOutput;
  }

  public static boolean isFolder(String s) {
    for (String ext : Exporter.FILE_EXT) {
      if (s.endsWith(ext)) {
        return false;
      }
    }
    return true;
  }

  public static int getModelType(String filename) {
    for(int i = 0; i < FILE_EXT.length; i++) {
      int begin = filename.length() - FILE_EXT[i].length();
      if (begin >= 0)
        if (filename.substring(begin).contains(FILE_EXT[i]))
          return i;
    }
    return -1;
  }

  public static String getMtlResource(String obj)
  {
    //closed on every path: an open file cannot be renamed on some file systems (export())
    try (Scanner sc = new Scanner(new FileInputStream(obj)))
    {
      while(sc.hasNext()) {
        String line = sc.nextLine();
        if (line.startsWith("mtllib")) {
          return line.substring(7);
        }
      }
    } catch (Exception e)
    {
      e.printStackTrace();
    }
    return null;
  }

  /** The files an .obj refers to (its .mtl, .mtl.png and textures), by name. */
  public static ArrayList<String> getObjResources(File file)
  {
    HashSet<String> files = new HashSet<>();
    ArrayList<String> output = new ArrayList<>();
    String mtlLib = getMtlResource(file.getAbsolutePath());
    if (mtlLib != null) {
      output.add(mtlLib);
      output.add(mtlLib + ".png");
      try (Scanner sc = new Scanner(new FileInputStream(new File(file.getParent(), mtlLib))))
      {
        while(sc.hasNext()) {
          String line = sc.nextLine();
          if (line.startsWith("map_") || line.startsWith("norm")) {
            String filename = line.substring(line.indexOf(" ") + 1);
            if (!files.contains(filename)) {
              files.add(filename);
              output.add(filename);
            }
          }
        }
      } catch (Exception e)
      {
        e.printStackTrace();
      }
    }
    return output;
  }

  public static void makeStructure(String path) {
    //get list of files
    ArrayList<String> files = AbstractActivity.listFiles(new File(path));
    if (files.isEmpty())
      return;
    Collections.sort(files, String::compareTo);
    ArrayList<String> models = new ArrayList<>();
    for(String s : files)
      if(new File(s).isFile())
        if(getModelType(s) >= 0)
          models.add(s);

    //restructure models
    for (String s : models) {

      //create temp folder
      File temp = new File(path, "temp");
      if (temp.exists())
        AbstractActivity.deleteRecursive(temp);
      temp.mkdir();

      //get model files
      ArrayList<String> res = new ArrayList<>();
      File gpsFile = new File(path, "position.txt");
      if (gpsFile.exists())
        res.add(gpsFile.getName());
      if (Exporter.FILE_EXT[getModelType(s)].compareTo(Exporter.EXT_OBJ) == 0) {
        res.addAll(getObjResources(new File(s)));
      }
      res.add(new File(s).getName());

      //restructure
      for (String r : res) {
        File f = new File(path, r);
        if (f.exists())
          f.renameTo(new File(temp, r));
      }
      temp.renameTo(new File(s));
    }
  }
}
