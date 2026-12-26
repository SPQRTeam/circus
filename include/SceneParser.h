#pragma once

#include <yaml-cpp/yaml.h>

#include <Eigen/Eigen>
#include <memory>
#include <pugixml.hpp>
#include <string>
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
        std::string fieldName;  // deploy.field
        FieldConfig field;
        std::vector<std::string> plugins;  // enabled in simulation.yaml (plugins.<name>: true)
        bool cameraDepth = true;           // cameras.depth: the robot cameras render depth frames too
        double cameraFps = 30.0;           // cameras.fps: frames a second of simulation time of each robot camera
        bool robotsPipelined = true;       // robots.pipelined: the robots compute their torques while the next physics step runs
};

struct SceneSpec {
        SimulationConfig simulationConfig;
        std::vector<std::shared_ptr<Team>> teams;
        std::vector<ObstacleSpec> obstacles;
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

        unordered_set<string> robotTypes;
        YAML::Node sceneRoot;
        SceneSpec scene;
        BallSpec ballSpec;
};

}  // namespace spqr
