# Parallax's own engine: test results

Date: 2026-12-22. Engine: [`engine/`](../../engine/README.md). Tools: [`tools/engine_eval/`](../../tools/engine_eval/README.md).
Raw numbers: [`results/`](results/) (`own` = ours, `se2` = supereight2).

## In short

- **At the same 4 cm, it is about as good as Tango3DR.** It is slightly closer to the measured depth, but
  leaves more small holes and more loose pieces.
- **At 2 to 1.5 cm it does show finer real detail, but modestly**, and mainly on nearby objects. On flat
  walls the extra triangles are mostly noise.
- **2 cm is enough.** 1.5 cm is no more accurate and has about twice the triangles. 1 cm adds nothing.
  The limit is ARCore's depth, not the engine.
- **It is better than the supereight2 it started from** in most measures at the same settings: fewer holes,
  usually fewer pieces, less memory, faster. Accuracy is the same.
- **On the phone it leaves plenty of room for 30 fps at 4 and 3 cm**, measured outside the app.

## What was compared

Three real scans from the phone, replayed with the same pictures, poses and depth points:
**desk** (67 frames), **wall** (135) and **room** (281). Tango3DR's models of desk and wall came from the
app, at its default 4 cm. There is no Tango3DR model of the room.

There is no laser-scanned truth to compare with. "Missing" and "new" are relative to Tango3DR's model.

## Pictures

Left to right: Tango3DR 4 cm, ours 4 cm, stock supereight2 1.5 cm, ours 1.5 cm. Compare the shapes in the
top rows. Tango3DR's colours are sharper because its model has textures (photos on the surface). Ours has
one colour per point so far; textures are a later part.

![Desk](desk.png)
![Backpack and cap on a door](wall_backpack.png)
![Posters](wall_posters.png)

## Shape

Missing: Tango3DR surface with nothing of ours within 5 cm. New: the reverse. Open edges: share of triangle
edges at a border or hole. "Same settings" rows drop pieces under 9 points, for both engines. "Default"
rows are what the app would get.

| desk (6.1 m²) | triangles | missing m² | new m² | pieces | open edges |
|---|---:|---:|---:|---:|---:|
| Tango3DR 4 cm | 10,644 | | | 1 | 5.1 % |
| supereight2 4 cm | 10,297 | 0.20 | 0.29 | 18 | 11.7 % |
| **ours 4 cm**, same settings | 10,938 | 0.13 | 0.30 | 15 | 8.2 % |
| supereight2 1.5 cm | 95,283 | 0.07 | 0.76 | 242 | 8.1 % |
| ours 1.5 cm, same settings | 99,645 | 0.06 | 0.77 | 181 | 6.3 % |
| **ours 2 cm, default** | 50,769 | 0.10 | 0.55 | 16 | 5.9 % |
| **ours 1.5 cm, default** | 99,675 | 0.06 | 0.71 | 23 | 4.6 % |

| wall (20.9 m²) | triangles | missing m² | new m² | pieces | open edges |
|---|---:|---:|---:|---:|---:|
| Tango3DR 4 cm | 35,783 | | | 3 | 5.0 % |
| supereight2 4 cm | 34,132 | 0.61 | 0.55 | 34 | 7.7 % |
| **ours 4 cm**, same settings | 34,837 | 0.53 | 0.47 | 26 | 6.1 % |
| supereight2 1.5 cm | 341,152 | 0.47 | 2.97 | 468 | 5.6 % |
| ours 1.5 cm, same settings | 347,218 | 0.39 | 2.91 | 472 | 4.7 % |
| **ours 2 cm, default** | 169,294 | 0.42 | 1.49 | 37 | 4.4 % |
| **ours 1.5 cm, default** | 328,727 | 0.35 | 1.95 | 43 | 3.6 % |

Room at 1.5 cm, without a piece filter in either: supereight2 has 850 pieces and 6.2 % open edges, ours
615 and 4.6 %. With our default filter: 68 pieces and 4.0 %.

**Flat areas** (roughness in mm, and share of the area with holes; lower is better):

| | Tango3DR 4 cm | supereight2 1.5 cm | ours 4 cm | ours 1.5 cm default |
|---|---:|---:|---:|---:|
| desk, P4 | 5.8, 0 % | 5.8, 0 % | 5.6, 0 % | 5.1, 0 % |
| desk, largest area P1 | **14.0, 15 %** | 14.3, 37 % | 15.1, 32 % | 15.9, 28 % |
| wall, largest area P1 | **10.4, 3 %** | 13.7, 2 % | 11.8, 4 % | 12.5, 3 % |
| wall, P3 | 12.4, 0 % | 8.7, 1 % | 11.0, 0 % | 8.4, 1 % |
| wall, P5 | **9.5, 11 %** | 17.2, 11 % | 9.8, 11 % | 11.7, 12 % |
| wall, smallest area P6 | **9.9, 5 %** | 23.8, 28 % | 17.5, 3 % | 22.5, 20 % |

All areas are in the raw numbers. **Tango3DR is smoother on several wall areas**, clearly so on P6.

**Edge sharpness** could be measured on one edge only (the chest's top), so it proves little. Rounded
width: Tango3DR 47 mm, ours 30 mm at 4 cm and 38 to 50 mm at 2 to 1.5 cm, supereight2 34 to 41 mm.
There is no clear winner.

## Is the finer detail real?

Test: leave out every 8th depth frame and its neighbours, build the model from the rest, then compare it
with the frames left out. Noise can't pass this test; real shape can. "Fine shape" is how well small bumps
and dents agree (1 = perfectly).

| typical error, mm (fine shape) | Tango3DR 4 cm * | ours 4 cm | 3 cm | 2 cm | 1.5 cm | 1 cm |
|---|---:|---:|---:|---:|---:|---:|
| desk | 12.4 (0.62) | 11.6 (0.64) | 11.1 (0.70) | 10.9 (0.72) | 10.8 (0.72) | 10.8 (0.73) |
| wall | 17.5 | 19.2 (0.43) | 18.7 | 18.5 (0.41) | 18.5 (0.44) | 18.5 |
| room | no model | 19.2 (0.52) | | 18.4 (0.58) | 18.4 (0.58) | |

\* Tango3DR had already seen the left-out frames, which helps it. When ours sees all frames too, the errors are:

| typical error, mm | Tango3DR 4 cm | ours 4 cm | ours 2 cm | ours 1.5 cm | supereight2 1.5 cm |
|---|---:|---:|---:|---:|---:|
| desk | 12.5 | 11.4 | 10.4 | 10.4 | 10.1 |
| wall | 17.1 | 16.7 | 15.6 | 15.5 | 14.7 |

supereight2 follows the depth a little closer here because it used a thinner band around the surface (6 cm).
With 6 cm ours gets 10.1 and 14.6. The default is 8 cm because it gives smoother walls and fewer loose
pieces; on the wall the fine shape agrees better too (0.49 against 0.40).

So the finer detail is **real but small on objects** (desk, room), and on the wall it is **mostly more
triangles and noise**. The gain ends at 2 cm. One pixel of ARCore's depth covers about 0.8 cm at 1 m
distance and 2.4 cm at 3 m, with about 1 cm of noise on top.

These depth frames come from the same phone camera, so an error ARCore always makes would not show.

## Speed on the phone

Galaxy S20 FE, engine alone in a small command-line program, one thread. Per frame: fuse the depth, then
re-mesh what changed. Milliseconds: median / 90 % of the frames are faster than this.

| room scan | fuse | re-mesh | together | 90 % value, last quarter of the scan |
|---|---:|---:|---:|---:|
| **4 cm** | 2.1 / 2.6 | 1.8 / 2.7 | **3.9 / 5.2** | 5.1 |
| **3 cm** | 2.8 / 3.8 | 3.0 / 4.5 | **5.8 / 8.3** | 8.1 |
| 2 cm | 5.7 / 8.3 | 7.3 / 12.0 | 13.4 / 20.5 | 20.9 |
| 4 cm, scan replayed three times (843 frames) | 2.1 / 2.7 | 1.8 / 2.9 | 4.0 / 5.5 | 5.8 |
| 4 cm, all cores kept busy by other work | 4.5 / 14.7 | 3.1 / 14.1 | 11.9 / 27.0 | 28.7 |
| 3 cm, all cores kept busy by other work | 7.1 / 16.7 | 7.1 / 19.9 | 15.8 / 34.2 | 43.1 |
| 4 cm, only the phone's slow cores | 11.6 / 14.5 | 9.1 / 14.1 | 21.1 / 28.1 | 28.4 |

Desk and wall are faster: 2.7 / 3.3 and 2.2 / 3.2 ms at 4 cm.

- 30 fps allows 33 ms per frame. Tango3DR takes 27 / 49 ms in the app, **but that was measured in the
  running app**, with ARCore, the display and a warm phone. Ours ran alone on a cool phone. The busy and
  slow-core rows are a rough stand-in. Only a test in the app will tell.
- Replaying three times shows that more frames don't slow it down. It does not test a larger space; the
  time grows with how much is in view.
- Rebuild at 1.5 cm after the scan: desk 0.5 s, wall 0.9 s, room 2.9 s, without reading the files.

## Memory

| engine's voxels, MB | desk 1.5 cm | wall 1.5 cm | room 1.5 cm | room 4 cm |
|---|---:|---:|---:|---:|
| supereight2 | 12 | 34 | 43 | |
| ours | 10 | 30 | 36 | 3.6 |

supereight2 is shown with a 6 cm band around the surface, ours with its default 8 cm. Tango3DR's memory
could not be measured separately.

## Tried and dropped

- Smoother reading of the depth image between pixels: no better.
- Trusting far depth less: hardly any difference.
- Cutting away the ragged rim of the surface: loses real surface.
- Weight caps from 10 to 100: equally accurate, so the lowest-risk 20 was kept; moved things clear sooner.
