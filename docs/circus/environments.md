# General environments and object models

A scene with an `environment` key is a general (non-soccer) scene: a floor plus objects, no field,
no ball and no game. The official GameController (referee, header panel, Game Controller tool) only
runs in soccer scenes; the sidebar console stays, with `mvr` to move a robot anywhere (no field
bounds, and no collision check: keep it clear of objects).

The GameController is built from the framework's `external/GameController` submodule (Rust, with
cargo). CMake enables it when that directory exists; `-DCIRCUS_WITH_GAMECONTROLLER=OFF` turns it off,
and circus then only loads general scenes.

```yaml
environment:
  floor:
    center: [9.5, 2.0]   # [m] centre of the visible floor
    size: [17.0, 14.0]   # [m] visible extent; the collision plane is infinite
    square: 0.5          # [m] side of one checkerboard square
  objects:
    - {name: wall_north, type: box, size: [12.0, 0.15, 2.5], position: [10.0, 8.0, 1.25]}
    - {name: sofa, model: sofa, position: [14.9, -2.3, 0.0], orientation: [0.0, 0.0, -1.47]}
    - {name: coke, model: coke_can, dynamic: true, mass: 0.39, position: [10.3, -0.3, 0.785]}
```

Every object is a body placed at `position` with `orientation` = `[roll, pitch, yaw]` in radians,
with the SDF/ROS convention (R = Rz(yaw) Ry(pitch) Rx(roll)). Static objects are welded to the world;
`dynamic: true` adds a free joint and needs a `mass` (from the model when omitted).

Its geometry is one of:

| key | geometry |
| --- | --- |
| `model: <name>` | an object model from the library (below) |
| `mesh: <file>` | one mesh, visual and collision (convex hull); looked up in the framework's `src/app/sim/meshes`, then in `resources/meshes` |
| `type: box \| cylinder \| sphere \| capsule` + `size` | one primitive; box `size` is the full `[x, y, z]`, cylinder/capsule `[radius, height]`, sphere `[radius]` |
| `parts: [...]` | several meshes/primitives, each with its own `position`/`orientation` in the object frame |

`rgba`, `texture` (PNG), `scale` and `collision: false` can be set on inline geometry. Use inline
geometry for architecture (walls, floors) and models for everything else.

## Object models

An object model is a directory with a `model.yaml` and the files it references:

```
<library>/<name>/
    model.yaml
    visual/*.obj        textured visual meshes, one per material
    textures/*.png      diffuse textures
    collision/*.obj     collision pieces
```

```yaml
name: tv_stand
source: https://fuel.gazebosim.org/1.0/OpenRobotics/models/TVStand
license: Creative Commons Attribution 4.0 International
mass: 1.0                      # [kg] default when the object is dynamic
visual:
  - {mesh: visual/TVStand.obj, texture: textures/TVStand_Diffuse.png}
collision:
  - {mesh: collision/TVStand_Col_0.obj}
  - {type: box, size: [0.3, 0.2, 0.1], position: [0.0, 0.0, 0.05]}
```

Libraries are searched in order: the framework's `src/app/sim/objects` (`FRAMEWORK_PATH` or
`PIXI_PROJECT_ROOT`), then circus' `resources/objects`.

Visuals and collisions are separate geoms, as in SDF:

- **visual** geoms are rendered (group 1) and never collide; they carry no mass;
- **collision** geoms collide and are hidden (group 3, toggle the group in the viewer to see them);
  a dynamic object's mass is split among them.

MuJoCo collides with the **convex hull** of a mesh, so a collision mesh must be convex, or a set of
convex pieces. Inline geometry (`mesh`/`type`/`parts`) is both visual and collision (group 0).

## Importing models from Gazebo Fuel

`tools/import_fuel_model.py` turns a [Gazebo Fuel](https://app.gazebosim.org/fuel/models) model into
an object model. It needs only Python 3 (ffmpeg, if installed, converts JPG textures and downscales
big ones).

```bash
python3 tools/import_fuel_model.py OpenRobotics/TVStand --name tv_stand \
    --out $FRAMEWORK_PATH/src/app/sim/objects
python3 tools/import_fuel_model.py "GoogleResearch/Room_Essentials_Mug_White_Yellow" --name mug --mass 0.3
```

It reads the model's SDF and:

- converts visual meshes (OBJ, COLLADA, STL) to OBJ, one file per material, with its diffuse
  texture (MTL `map_Kd`, COLLADA effects, SDF PBR albedo maps or Ogre material scripts) as PNG;
- bakes SDF link/visual/collision poses, mesh scales and COLLADA units / up axis into the output;
- keeps SDF collision primitives as primitives, and splits collision meshes into their connected
  components, so a `_Col` mesh made of boxes becomes one convex piece per box;
- records the source URL and the license (most Fuel models are CC-BY 4.0: credit the author).

Check the result in the viewer: a collision piece that is not convex is filled by its hull.
