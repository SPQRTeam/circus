# circus

<div align="center">
  <img src="assets/logo.png" alt="circus Logo" width="250"/>
</div>

**circus** is a multi-platform humanoid robot soccer simulator built on top of MuJoCo. It supports mixed teams of robots, enabling realistic and flexible RoboCup simulations. Designed for research and development, circus provides accurate physics, advanced robot models, and seamless integration across operating systems.

## Install

This project uses pixi to declare and reproduce the build/runtime dependency environment. See [pixi.toml](pixi.toml) for the dependency list and build configuration, and see [CMakeLists.txt](CMakeLists.txt) for the CMake build setup.

#### Overview
- pixi manages the environment and dependencies defined in [pixi.toml](pixi.toml).
- CMake is used to configure and build the native C++ targets defined in [CMakeLists.txt](CMakeLists.txt).
- The main executable target is `main` (entrypoint: [src/main.cpp](src/main.cpp)) and is placed in the build directory.

#### Prerequisites
- pixi installed (install following pixi project documentation).

### Build
From the project root run:
```
pixi build [-v]
```
This instructs pixi to create the environment specified in [pixi.toml](pixi.toml) and install declared host/development dependencies.

### Run
```
pixi run circus [--config <dir>] [--scene <name|path>] [--paths <file>] [--connect-mode shm|socket] [--no-images]
```
- `--config`: the configuration directory (below). Default: [resources/config](resources/config), the complete example.
- `--scene`: a scene name, looked up in `<config>/scenes/` (e.g. `1v0_T1`), or a path to a scene file.
- `--paths`: values of the `<name>` placeholders in `framework.yaml` volumes. Default: `resources/config/path_constants.yaml`.

## Configuration directory

Everything circus reads about a game comes from one directory, passed with `--config`, or from the paths
its `simulation.yaml` names. Circus reads no environment variable and guesses no path to find them. A robot
framework keeps this directory in its own tree and points `fieldsDir` at its own field files, so that the
field circus builds is the very file its robots read. [resources/config](resources/config) is a complete example.

```
<config>/
  simulation.yaml               # required
  framework.yaml                # required to start the robot containers
  scenes/<scene>.yaml           # the scenes --scene names
  fields/<field>.yaml           # in the example; anywhere fieldsDir points
```

**simulation.yaml**
```yaml
fieldsDir: fields       # the directory of the field files, relative to simulation.yaml
deploy:                 # shared with the robot framework, which lays it over its own deploy config
  field: fieldAdultSize # <fieldsDir>/fieldAdultSize.yaml: the field circus builds and the robots play on
plugins:
  Statistics: true                   # panel with physics rate, load, camera frame rates
  RoboCup_HSL_GameController: true   # plugins/<name>: true runs it in the simulation
cameras:                # optional: the robots' cameras
  fps: 30               # frames a second of simulation time, of each camera
  depth: true           # false: no depth frames, for a framework that does not use them
robots:                 # optional, shm mode only
  pipelined: true       # torques computed while the next physics step runs, applied one step later; false: lockstep
```
`deploy` may hold any other key of the framework: circus reads only `field`.

**framework.yaml**: the Docker image run for every robot, and its volumes (`host:container`). A host path
is either `<name>/...`, with `name` taken from the `--paths` file, or relative to `<config>`.
```yaml
image: my-robot-framework:latest
volumes:
  - "<framework>:/app/framework"
  - ".:/app/framework/config"
```

**scenes/\<scene\>.yaml**: the teams (one or two) and their robots, and optional obstacles.
```yaml
teams:
  red:                          # red defends the -x goal, blue the +x goal
    number: 1                   # GameController team number
    players:
      - type: Booster-T1        # Booster-T1 | Booster-T2 | Booster-K1
        number: 1               # jersey number
        pose: [-3.0, 0.0, 0.0]  # x, y [m], theta [rad]; the robot stands at its own height
```

**\<fieldsDir\>/\<field\>.yaml**: field dimensions [m]: `length`, `width`, `centerRadius`, `goalAreaLength`,
`goalAreaWidth`, `penaltyAreaLength`, `penaltyAreaWidth`, `penaltyMarkDistance`, `goalWidth`,
`goalHeight`, `goalDepth`, `lineWidth`, `ballRadius`.

A robot whose penalty is removed is put back on its own touchline, level with its own penalty mark,
facing the field: the robot framework can reset its localization there from the field alone.

### What each robot container receives
Environment variables: `CIRCUS_SIMULATION=1` (it runs in the simulator), `TEAM_NUMBER`, `PLAYER_NUMBER`,
`TEAM_COLOR` (red | blue), `ROBOT_MODEL` (T1 | T2 | K1), `SPAWN_X`, `SPAWN_Y`, `SPAWN_THETA` (scene pose,
world frame), `ROBOT_NAME`.

### Links
- pixi configuration: [pixi.toml](pixi.toml)
- Build configuration: [CMakeLists.txt](CMakeLists.txt)
- C++ entrypoint: [src/main.cpp](src/main.cpp)
