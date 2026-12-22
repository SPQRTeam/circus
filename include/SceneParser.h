#pragma once

#include <yaml-cpp/yaml.h>

#include <Eigen/Eigen>
#include <filesystem>
#include <memory>
#include <pugixml.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "Team.h"
#include "robots/Robot.h"

using namespace pugi;
using namespace std;
using namespace Eigen;

namespace spqr {

struct BallSpec {
        Vector3d position;
};

struct ObstacleSpec {
        std::string type;       // "box", "cylinder", "sphere", etc.
        Vector3d position;      // [x, y, z]
        Vector3d orientation;   // [roll, pitch, yaw] in radians
        Vector3d size;          // Dimensions depending on type
        std::string name = "";  // Optional name for the obstacle
};

// What a geom of an environment object is for. Object models keep visuals (textured meshes that do not
// collide) apart from collisions (primitives or convex pieces, not rendered), as SDF does.
enum class GeomRole { VisualAndCollision, Visual, Collision };

// One geom of an environment object: a mesh or a primitive, posed relative to the object.
struct EnvironmentGeomSpec {
        std::string type = "mesh";                         // "mesh", "box", "cylinder", "sphere", "capsule"
        std::string mesh;                                  // mesh only: resolved path to an .obj/.stl
        std::string texture;                               // optional: resolved path to a PNG diffuse texture
        Vector3d size = Vector3d::Zero();                  // box: full [x, y, z]; cylinder/capsule: [radius, height]; sphere: [radius]
        Vector3d position = Vector3d::Zero();              // [x, y, z] in the object frame
        Vector3d orientation = Vector3d::Zero();           // [roll, pitch, yaw] in radians (SDF/ROS convention), in the object frame
        Vector3d scale = Vector3d::Ones();                 // mesh only: per-axis scale
        Vector4d rgba = Vector4d(0.55, 0.38, 0.22, 1.0);   // default: wood brown; ignored when textured
        GeomRole role = GeomRole::VisualAndCollision;
};

// A reusable object from the object library: <library>/<name>/model.yaml plus its meshes and textures.
// Libraries are src/app/sim/objects in the framework, then resources/objects in circus.
// See tools/import_fuel_model.py to create one from a Gazebo Fuel model.
struct ObjectModelSpec {
        std::string name;
        std::string directory;
        double mass = 1.0;                       // [kg] default mass when the object is dynamic
        std::vector<EnvironmentGeomSpec> geoms;  // visuals and collisions
};

// An object placed in a general (non-soccer) environment: one or more geoms in a body, either written
// inline (mesh / primitive / parts) or taken from an object model (model: <name>).
// Static objects are welded to the world; dynamic ones get a free joint (e.g. cans to pick up).
struct EnvironmentObjectSpec {
        std::string name;
        Vector3d position = Vector3d::Zero();      // [x, y, z]
        Vector3d orientation = Vector3d::Zero();   // [roll, pitch, yaw] in radians (SDF/ROS convention)
        bool dynamic = false;
        double mass = 0.0;                         // [kg] dynamic only, split evenly among the colliding geoms
        std::vector<EnvironmentGeomSpec> geoms;
};

// A general environment that replaces the soccer field: a checkerboard floor plus objects.
struct EnvironmentSpec {
        bool enabled = false;
        Vector2d floorCenter = Vector2d::Zero();    // [m] centre of the visible floor
        Vector2d floorSize = Vector2d(10.0, 10.0);  // [m] visible floor extent (collision plane is infinite)
        double squareSize = 0.5;                    // [m] side of one checkerboard square
        Vector3d rgb1 = Vector3d(0.85, 0.85, 0.85);
        Vector3d rgb2 = Vector3d(0.15, 0.15, 0.15);
        std::vector<EnvironmentObjectSpec> objects;
};

struct FieldConfig {
        float length = 14.0f;  // along x, the long side
        float width = 9.0f;    // along y
        float center_radius = 1.5f;
        float goal_area_length = 1.0f;
        float goal_area_width = 4.0f;
        float penalty_area_length = 3.0f;
        float penalty_area_width = 6.5f;
        float penalty_mark_distance = 2.1f;
        float goal_width = 2.6f;
        float goal_height = 1.8f;
        float goal_depth = 0.6f;
        float line_width = 0.08f;
        float ball_radius = 0.11f;
};

struct SimulationConfig {
        std::string configDir;  // the --config directory (see README): simulation.yaml, framework.yaml, scenes/
        YAML::Node settings;    // the whole simulation.yaml, for the settings of the plugins
        bool soccer = true;     // false in general environments: no field, ball or game
        std::string fieldName;  // deploy.field
        FieldConfig field;
        std::vector<std::string> plugins;  // enabled in simulation.yaml (plugins.<name>: true)
};

struct SceneSpec {
        SimulationConfig simulationConfig;
        std::vector<std::shared_ptr<Team>> teams;
        std::vector<ObstacleSpec> obstacles;
        EnvironmentSpec environment;

        // Soccer scenes have a field, a ball and a referee (GameController); a general environment has none of them.
        bool isSoccer() const {
            return !environment.enabled;
        }
};

class SceneParser {
    public:
        SceneParser(const string& yamlPath, const string& configDir);
        string buildMuJoCoXml();
        const SceneSpec& getSceneInfo() const {
            return scene;
        }

    private:
        void buildRobotCommon(const string& robotType, xml_node& mujoco);
        void buildRobotInstance(const shared_ptr<Robot>& robotSpec, xml_node& worldbody, xml_node& actuator, xml_node& sensor);
        void prefixSubtree(xml_node& root, const std::string& robotName);
        void addObstaclesToMuJoCo(xml_node& worldbody);
        void parseEnvironment(const YAML::Node& environmentNode);
        void addEnvironmentToMuJoCo(xml_node& mujoco);
        static EnvironmentGeomSpec parseEnvironmentGeom(const YAML::Node& node, const EnvironmentGeomSpec& defaults, const string& objectName,
                                                        bool requireShape, bool readPose, const filesystem::path& baseDir = {});
        const ObjectModelSpec& loadObjectModel(const string& name);
        static string resolveMeshPath(const string& mesh);
        static filesystem::path resolveObjectModelDir(const string& name);

        unordered_set<string> robotTypes;
        YAML::Node sceneRoot;
        SceneSpec scene;
        BallSpec ballSpec;
        unordered_map<string, ObjectModelSpec> objectModels;  // cache, by name
};

}  // namespace spqr
