#include "SceneParser.h"

#include <yaml-cpp/node/node.h>
#include <yaml-cpp/node/parse.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <stack>
#include <stdexcept>

#include "FieldGenerator.h"
#include "RobotManager.h"
#include "Team.h"
#include "robots/Robot.h"

using namespace pugi;
using namespace std;
namespace spqr {

SceneParser::SceneParser(const string& yamlPath) {
    sceneRoot = YAML::LoadFile(yamlPath);

    // Load simulation config
    if (!sceneRoot["simulation_config"])
        throw runtime_error("Scene missing 'simulation_config' entry.");

    // Simulation configs are owned by maximus (src/app/sim/simulation_configs). Resolve them from
    // the framework tree (FRAMEWORK_PATH / PIXI_PROJECT_ROOT) so circus and maximus stay in sync,
    // falling back to circus' own resources for standalone use.
    string simConfigName = sceneRoot["simulation_config"].as<string>();
    const string simConfigFileName = simConfigName + ".yaml";
    filesystem::path simConfigPath;
    const char* fwkRoot = std::getenv("FRAMEWORK_PATH") ? std::getenv("FRAMEWORK_PATH") : std::getenv("PIXI_PROJECT_ROOT");
    if (fwkRoot) {
        filesystem::path maximusSimConfigPath = filesystem::path(fwkRoot) / "src" / "app" / "sim" / "simulation_configs" / simConfigFileName;
        if (filesystem::exists(maximusSimConfigPath))
            simConfigPath = maximusSimConfigPath;
    }
    if (simConfigPath.empty())
        simConfigPath = filesystem::path(PROJECT_ROOT) / "resources" / "config" / "simulation_configs" / simConfigFileName;

    if (!filesystem::exists(simConfigPath))
        throw runtime_error("Simulation config file does not exist: " + simConfigPath.string());

    YAML::Node simConfigRoot = YAML::LoadFile(simConfigPath.string());

    // Load simulation settings
    if (simConfigRoot["simulation"]) {
        const YAML::Node& simNode = simConfigRoot["simulation"];
        scene.simulationConfig.simulation.max_simulation_time = simNode["max_simulation_time"].as<int>(-1);
    }

    // Load game configuration
    if (simConfigRoot["game"]) {
        const YAML::Node& gameNode = simConfigRoot["game"];
        scene.simulationConfig.game.field = gameNode["field"].as<string>("fieldAdultSize");
        scene.simulationConfig.game.game_state_logging = gameNode["game_state_logging"].as<bool>(true);
        scene.simulationConfig.game.game_state_logging_path = gameNode["game_state_logging_path"].as<string>("game_state.log");
        scene.simulationConfig.game.game_state_logging_interval = gameNode["game_state_logging_interval"].as<float>(1.0f);
        scene.simulationConfig.game.game_duration = gameNode["game_duration"].as<int>(600);
        scene.simulationConfig.game.automatic_restart = gameNode["automatic_restart"].as<bool>(true);
        scene.simulationConfig.game.initial_phase_duration = gameNode["initial_phase_duration"].as<int>(30);
        scene.simulationConfig.game.ready_phase_duration = gameNode["ready_phase_duration"].as<int>(45);
        scene.simulationConfig.game.set_phase_duration = gameNode["set_phase_duration"].as<int>(10);
        scene.simulationConfig.game.kickoff_subphase_duration = gameNode["kickoff_subphase_duration"].as<int>(10);
        scene.simulationConfig.game.other_subphase_duration = gameNode["other_subphase_duration"].as<int>(30);
        scene.simulationConfig.game.first_kickoff_team = gameNode["first_kickoff_team"].as<string>("red");
        scene.simulationConfig.game.penalty_duration = gameNode["penalty_duration"].as<int>(45);
    }

    // A general environment has no field: only soccer scenes need a field config.
    if (!sceneRoot["environment"]) {
        // Field configs are owned by maximus (src/app/config/fields). Resolve them from the
        // framework tree (FRAMEWORK_PATH / PIXI_PROJECT_ROOT) so circus and maximus stay in sync,
        // falling back to circus' own resources for standalone use.
        const string fieldFileName = scene.simulationConfig.game.field + ".yaml";
        filesystem::path fieldPath;
        if (fwkRoot) {
            filesystem::path maximusFieldPath = filesystem::path(fwkRoot) / "src" / "app" / "config" / "fields" / fieldFileName;
            if (filesystem::exists(maximusFieldPath))
                fieldPath = maximusFieldPath;
        }
        if (fieldPath.empty())
            fieldPath = filesystem::path(PROJECT_ROOT) / "resources" / "config" / "fields" / fieldFileName;
        if (!filesystem::exists(fieldPath))
            throw runtime_error("Field config file does not exist: " + fieldPath.string());

        YAML::Node fieldConfigRoot = YAML::LoadFile(fieldPath.string());

        scene.simulationConfig.field.width = fieldConfigRoot["width"].as<float>();
        scene.simulationConfig.field.height = fieldConfigRoot["height"].as<float>();
        scene.simulationConfig.field.center_radius = fieldConfigRoot["centerRadius"].as<float>();
        scene.simulationConfig.field.goal_area_width = fieldConfigRoot["goalAreaWidth"].as<float>();
        scene.simulationConfig.field.goal_area_height = fieldConfigRoot["goalAreaHeight"].as<float>();
        scene.simulationConfig.field.penalty_area_width = fieldConfigRoot["penaltyAreaWidth"].as<float>();
        scene.simulationConfig.field.penalty_area_height = fieldConfigRoot["penaltyAreaHeight"].as<float>();
        scene.simulationConfig.field.penalty_mark_distance = fieldConfigRoot["penaltyMarkDistance"].as<float>();
        scene.simulationConfig.field.goal_width = fieldConfigRoot["goalWidth"].as<float>();
        scene.simulationConfig.field.goal_height = fieldConfigRoot["goalHeight"].as<float>();
        scene.simulationConfig.field.goal_depth = fieldConfigRoot["goalDepth"].as<float>();
        scene.simulationConfig.field.line_width = fieldConfigRoot["lineWidth"].as<float>();
        scene.simulationConfig.field.ball_radius = fieldConfigRoot["ballRadius"].as<float>();
    }

    ballSpec.position = Eigen::Vector3d(0.0, 0.0, 0.12);

    const YAML::Node& teamsNode = sceneRoot["teams"];
    if (!teamsNode || teamsNode.size() > 2) {
        throw runtime_error("Scene must contain one or two teams.");
    }

    for (const auto& team : teamsNode) {
        const string& teamName = team.first.as<string>();
        const YAML::Node& theTeamNode = team.second;

        const int& teamNumber = theTeamNode["number"].as<int>();
        const YAML::Node& robotsNode = theTeamNode["players"];

        if (!robotsNode.IsSequence())
            throw runtime_error("Each team must be a sequence of robots.");

        shared_ptr<Team> teamSpec = std::make_shared<Team>(teamName, teamNumber);

        uint8_t typeIndex = 0;
        for (const YAML::Node& robotNode : robotsNode) {
            if (!robotNode["type"])
                throw runtime_error("Robot missing type field.");
            if (!robotNode["number"])
                throw runtime_error("Robot missing jersey number");

            string robotType = robotNode["type"].as<string>();  // complete name <Brand>-<Model>
            uint8_t robotNumber = robotNode["number"].as<uint8_t>();
            string robotName = robotNode["name"] ? robotNode["name"].as<string>() : teamName + "_" + robotType + "_" + to_string(typeIndex++);
            // Role is taken from the scene if present; otherwise fall back to a number-based default.
            string robotRole = robotNode["role"]  ? robotNode["role"].as<string>() :
                               (robotNumber == 1) ? "Goalkeeper" :
                               (robotNumber == 2) ? "Defender" :
                                                    "Striker";
            Vector3d pos = Vector3d::Zero();
            Vector3d ori = Vector3d::Zero();

            if (robotNode["position"]) {
                for (int i = 0; i < 3; ++i)
                    pos[i] = robotNode["position"][i].as<double>();
            }

            if (robotNode["orientation"]) {
                for (int i = 0; i < 3; ++i)
                    ori[i] = robotNode["orientation"][i].as<double>();
            }

            shared_ptr<Robot> robot = RobotManager::instance().create(robotName, robotType, robotNumber, pos, ori, teamName, teamSpec, robotRole);

            robotTypes.insert(robotType);
            teamSpec->robots.push_back(std::move(robot));
        }

        scene.teams.push_back(teamSpec);
        TeamManager::instance().registerTeam(teamSpec);
    }

    // A general environment replaces the soccer field (and the ball)
    if (sceneRoot["environment"])
        parseEnvironment(sceneRoot["environment"]);

    // Parse obstacles if present
    if (sceneRoot["obstacles"]) {
        const YAML::Node& obstaclesNode = sceneRoot["obstacles"];
        if (obstaclesNode.IsSequence()) {
            uint8_t obstacleIndex = 0;
            for (const YAML::Node& obstacleNode : obstaclesNode) {
                if (!obstacleNode["type"]) {
                    throw runtime_error("Obstacle missing 'type' field.");
                }

                ObstacleSpec obstacle;
                obstacle.type = obstacleNode["type"].as<string>();
                obstacle.name = obstacleNode["name"] ? obstacleNode["name"].as<string>() : ("obstacle_" + to_string(obstacleIndex));

                // Parse position [x, y, z]
                if (obstacleNode["position"]) {
                    obstacle.position = Vector3d::Zero();
                    for (int i = 0; i < 3; ++i) {
                        obstacle.position[i] = obstacleNode["position"][i].as<double>();
                    }
                }

                // Parse orientation [roll, pitch, yaw] in radians
                if (obstacleNode["orientation"]) {
                    obstacle.orientation = Vector3d::Zero();
                    for (int i = 0; i < 3; ++i) {
                        obstacle.orientation[i] = obstacleNode["orientation"][i].as<double>();
                    }
                }

                // Parse size (meaning depends on shape type)
                if (obstacleNode["size"]) {
                    obstacle.size = Vector3d::Zero();
                    for (size_t i = 0; i < obstacleNode["size"].size(); ++i) {
                        if (i < 3)
                            obstacle.size[i] = obstacleNode["size"][i].as<double>();
                    }
                }

                scene.obstacles.push_back(obstacle);
                obstacleIndex++;
            }
        }
    }
}

string SceneParser::buildMuJoCoXml() {
    xml_document doc;

    xml_node mujoco = doc.append_child("mujoco");

    // TODO: The simulation options can be parametrized. I don't know if we may want to change the parameters.
    xml_node option = mujoco.append_child("option");
    option.append_attribute("timestep") = "0.002";
    option.append_attribute("iterations") = "50";
    option.append_attribute("tolerance") = "1e-10";
    option.append_attribute("solver") = "Newton";
    option.append_attribute("jacobian") = "dense";
    option.append_attribute("cone") = "pyramidal";
    // option.append_attribute("gravity") = "0 0 -9.81";

    xml_node compiler = mujoco.append_child("compiler");
    compiler.append_attribute("angle") = "radian";
    compiler.append_attribute("meshdir") = "resources/meshes/";

    if (scene.environment.enabled) {
        // General environment: checkerboard floor and static mesh objects, no field and no ball
        addEnvironmentToMuJoCo(mujoco);
    } else {
        // Generate field dynamically using FieldGenerator (includes ball)
        std::string meshDir = (filesystem::path(PROJECT_ROOT) / "resources" / "meshes").string();
        FieldGenerator::appendFieldToMuJoCo(mujoco, scene.simulationConfig.field, meshDir);
    }

    xml_node visual = mujoco.append_child("visual");
    xml_node map = visual.append_child("quality");
    // map.append_attribute("shadowsize") = "0";
    // The headlight follows the camera; it is kept dim so that it only lifts the shadows.
    xml_node headlight = visual.append_child("headlight");
    headlight.append_attribute("ambient") = "0.15 0.15 0.15";
    headlight.append_attribute("diffuse") = "0.3 0.3 0.3";
    headlight.append_attribute("specular") = "0 0 0";

    for (const string& robotType : robotTypes)
        buildRobotCommon(robotType, mujoco);

    xml_node asset = mujoco.append_child("asset");

    // TODO: This could be parametrized as well. Kinda useless.
    xml_node texture = asset.append_child("texture");
    texture.append_attribute("type") = "skybox";
    texture.append_attribute("builtin") = "gradient";
    texture.append_attribute("rgb1") = "1 1 1";
    texture.append_attribute("rgb2") = "1 1 1";
    texture.append_attribute("width") = "512";
    texture.append_attribute("height") = "512";

    xml_node worldbody = mujoco.append_child("worldbody");
    xml_node actuator = mujoco.append_child("actuator");
    xml_node sensor = mujoco.append_child("sensor");

    // A directional light from above shades the meshes. The ambient part is kept low because it
    // adds up with the headlight: with an almost full ambient light, light materials (the T2 is
    // almost white) saturate to a flat white.
    xml_node light = worldbody.append_child("light");
    light.append_attribute("ambient") = "0.3 0.3 0.3";
    light.append_attribute("diffuse") = "0.6 0.6 0.6";
    light.append_attribute("specular") = "0.1 0.1 0.1";
    light.append_attribute("pos") = "0 0 50";
    light.append_attribute("dir") = "0 0 -1";
    light.append_attribute("directional") = "true";
    light.append_attribute("castshadow") = "false";

    // Add obstacles to the scene
    addObstaclesToMuJoCo(worldbody);

    for (const shared_ptr<Team>& team : scene.teams) {
        for (const shared_ptr<Robot>& robot : team->robots) {
            buildRobotInstance(robot, worldbody, actuator, sensor);
        }
    }

    ostringstream oss;
    doc.save(oss, "  ");

    return oss.str();
}

void SceneParser::buildRobotCommon(const string& robotType, xml_node& mujoco) {
    filesystem::path commonPath = filesystem::path(PROJECT_ROOT) / "resources" / "robots" / robotType / "common.xml";
    if (!filesystem::exists(commonPath)) {
        throw runtime_error("Robot common file does not exist: " + commonPath.string());
    }
    xml_node include_node = mujoco.append_child("include");
    include_node.append_attribute("file") = commonPath.c_str();
}

void SceneParser::prefixSubtree(xml_node& root, const string& robotName) {
    // DFS traversal of the tree, appending the prefix robotName to all names
    stack<xml_node> stack;
    stack.push(root);

    while (!stack.empty()) {
        xml_node node = stack.top();
        stack.pop();

        for (xml_attribute attr : node.attributes()) {
            string current_attr(attr.name());
            // Not the cleanest solution, but tracking all the changed names would require O(n²). I hope this
            // heuristic is general enough.
            if (current_attr == "name" || current_attr == "joint" || current_attr == "objname" || current_attr == "site") {
                string original = attr.value();
                if (original.rfind(robotName, 0) != 0) {
                    attr.set_value((robotName + "_" + original).c_str());
                }
            }
        }

        for (xml_node child = node.last_child(); child; child = child.previous_sibling()) {
            stack.push(child);
        }
    }
}

void SceneParser::buildRobotInstance(const shared_ptr<Robot>& robotSpec, xml_node& worldbody, xml_node& actuator, xml_node& sensor) {
    filesystem::path instancePath = filesystem::path(PROJECT_ROOT) / "resources" / "robots" / robotSpec->type / "instance.xml";

    if (!filesystem::exists(instancePath)) {
        throw runtime_error("Robot instance file does not exist: " + instancePath.string());
    }

    xml_document instanceModel;
    if (!instanceModel.load_file(instancePath.c_str())) {
        throw runtime_error("Failed to load robot instance XML: " + instancePath.string());
    }

    xml_node mujoco = instanceModel.child("mujoco");

    xml_node worldbodyModel = mujoco.child("worldbody");
    xml_node sensorModel = mujoco.child("sensor");
    xml_node actuatorModel = mujoco.child("actuator");

    if (!worldbodyModel)
        throw runtime_error("Missing <worldbody> node in <mujoco>.");

    if (!sensorModel)
        throw runtime_error("Missing <sensor> node in <mujoco>.");

    if (!actuatorModel)
        throw runtime_error("Missing <actuator> node in <mujoco>.");

    if (distance(worldbodyModel.begin(), worldbodyModel.end()) != 1)
        throw runtime_error("<worldbody> must have exactly one direct child.");

    xml_node robotNode = *worldbodyModel.begin();

    std::ostringstream posStream;
    posStream << robotSpec->initPosition.x() << " " << robotSpec->initPosition.y() << " " << robotSpec->initPosition.z();
    xml_attribute posAttr = robotNode.attribute("pos");
    if (posAttr) {
        posAttr.set_value(posStream.str().c_str());
    } else {
        robotNode.append_attribute("pos") = posStream.str().c_str();
    }

    std::ostringstream oriStream;
    oriStream << robotSpec->initOrientation.x() << " " << robotSpec->initOrientation.y() << " " << robotSpec->initOrientation.z();
    xml_attribute eulerAttr = robotNode.attribute("euler");
    if (eulerAttr) {
        eulerAttr.set_value(oriStream.str().c_str());
    } else {
        robotNode.append_attribute("euler") = oriStream.str().c_str();
    }

    prefixSubtree(worldbodyModel, robotSpec->name);
    prefixSubtree(sensorModel, robotSpec->name);
    prefixSubtree(actuatorModel, robotSpec->name);

    // Set the Trunk body color based on robot's team color
    // Use a stack-based traversal to find all body nodes recursively
    std::stack<xml_node> nodeStack;
    for (xml_node child : worldbodyModel.children()) {
        nodeStack.push(child);
    }

    std::string expectedTrunkName = robotSpec->name + "_Trunk";
    bool foundTrunk = false;

    while (!nodeStack.empty() && !foundTrunk) {
        xml_node current = nodeStack.top();
        nodeStack.pop();

        if (strcmp(current.name(), "body") == 0) {
            const char* bodyName = current.attribute("name").value();
            if (strcmp(bodyName, expectedTrunkName.c_str()) == 0) {
                // Found the Trunk body, now find its visual geometry (class="visual")
                for (xml_node geom : current.children("geom")) {
                    // Robots whose common.xml prefixes its classes (e.g. "Booster-T2_visual") match too
                    const std::string geomClass = geom.attribute("class").value();
                    const std::string visualSuffix = "_visual";
                    if (geomClass == "visual" || (geomClass.size() > visualSuffix.size() && geomClass.ends_with(visualSuffix))) {
                        // Set the rgba attribute for this visual geometry
                        auto [r, g, b] = robotSpec->color;
                        std::ostringstream rgbaStream;
                        rgbaStream << (r / 255.0) << " " << (g / 255.0) << " " << (b / 255.0) << " 1";

                        xml_attribute rgbaAttr = geom.attribute("rgba");
                        if (rgbaAttr) {
                            rgbaAttr.set_value(rgbaStream.str().c_str());
                        } else {
                            geom.append_attribute("rgba") = rgbaStream.str().c_str();
                        }
                    }
                }

                // Hide number geometries that don't match the robot's number
                // Also assign all number geoms to group 4 so they can be hidden from robot cameras
                std::string correctNumName = robotSpec->name + "_num_" + std::to_string(robotSpec->number);
                for (xml_node geom : current.children("geom")) {
                    std::string geomName = geom.attribute("name").value();
                    // Check if this is a number geom (starts with robotName_num_)
                    std::string numPrefix = robotSpec->name + "_num_";
                    if (geomName.rfind(numPrefix, 0) == 0) {
                        // Set group 4 for all number geoms (invisible to robot cameras)
                        xml_attribute groupAttr = geom.attribute("group");
                        if (groupAttr) {
                            groupAttr.set_value("4");
                        } else {
                            geom.append_attribute("group") = "4";
                        }

                        if (geomName != correctNumName) {
                            // Hide this number by setting alpha to 0
                            xml_attribute rgbaAttr = geom.attribute("rgba");
                            if (rgbaAttr) {
                                rgbaAttr.set_value("1 1 1 0");
                            } else {
                                geom.append_attribute("rgba") = "1 1 1 0";
                            }
                        }
                    }
                }
                foundTrunk = true;
            }
        }

        // Add children to stack for traversal
        if (!foundTrunk) {
            for (xml_node child : current.children()) {
                nodeStack.push(child);
            }
        }
    }

    for (xml_node child : worldbodyModel.children()) {
        worldbody.append_copy(child);
    }

    for (xml_node child : sensorModel.children()) {
        sensor.append_copy(child);
    }

    for (xml_node child : actuatorModel.children()) {
        actuator.append_copy(child);
    }
}

void SceneParser::addObstaclesToMuJoCo(xml_node& worldbody) {
    for (const auto& obstacle : scene.obstacles) {
        xml_node body = worldbody.append_child("body");
        body.append_attribute("name") = obstacle.name.c_str();

        std::ostringstream posStream;
        posStream << obstacle.position.x() << " " << obstacle.position.y() << " " << obstacle.position.z();
        body.append_attribute("pos") = posStream.str().c_str();

        std::ostringstream eulerStream;
        eulerStream << obstacle.orientation.x() << " " << obstacle.orientation.y() << " " << obstacle.orientation.z();
        body.append_attribute("euler") = eulerStream.str().c_str();

        xml_node geom = body.append_child("geom");
        geom.append_attribute("name") = (obstacle.name + "_geom").c_str();
        geom.append_attribute("type") = obstacle.type.c_str();
        geom.append_attribute("mass") = "0";  // Static obstacle

        // Set dimensions based on type
        if (obstacle.type == "box") {
            std::ostringstream sizeStream;
            sizeStream << obstacle.size.x() / 2.0 << " " << obstacle.size.y() / 2.0 << " " << obstacle.size.z() / 2.0;
            geom.append_attribute("size") = sizeStream.str().c_str();
            geom.append_attribute("rgba") = "0.5 0.5 0.5 1.0";
        } else if (obstacle.type == "sphere") {
            std::ostringstream sizeStream;
            sizeStream << obstacle.size.x();
            geom.append_attribute("size") = sizeStream.str().c_str();
            geom.append_attribute("rgba") = "0.5 0.5 0.5 1.0";
        } else if (obstacle.type == "cylinder") {
            // For cylinder: size[0] = radius, size[1] = height
            std::ostringstream sizeStream;
            sizeStream << obstacle.size.x() << " " << obstacle.size.y() / 2.0;
            geom.append_attribute("size") = sizeStream.str().c_str();
            geom.append_attribute("rgba") = "0.5 0.5 0.5 1.0";
        } else if (obstacle.type == "capsule") {
            // For capsule: size[0] = radius, size[1] = height
            std::ostringstream sizeStream;
            sizeStream << obstacle.size.x() << " " << obstacle.size.y() / 2.0;
            geom.append_attribute("size") = sizeStream.str().c_str();
            geom.append_attribute("rgba") = "0.5 0.5 0.5 1.0";
        }
    }
}

namespace {

Vector3d readVector3(const YAML::Node& node, const Vector3d& fallback) {
    if (!node)
        return fallback;
    if (!node.IsSequence() || node.size() != 3)
        throw runtime_error("Expected a sequence of 3 numbers.");
    return Vector3d(node[0].as<double>(), node[1].as<double>(), node[2].as<double>());
}

string joinNumbers(std::initializer_list<double> values) {
    ostringstream oss;
    bool first = true;
    for (double v : values) {
        if (!first)
            oss << " ";
        oss << v;
        first = false;
    }
    return oss.str();
}

// [roll, pitch, yaw] as in SDF/ROS (R = Rz(yaw) Ry(pitch) Rx(roll)) to a MuJoCo quaternion "w x y z".
// MuJoCo's own euler attribute uses another axis sequence by default, so poses are always written as quat.
string rpyToQuat(const Vector3d& rpy) {
    const Quaterniond q = AngleAxisd(rpy.z(), Vector3d::UnitZ()) * AngleAxisd(rpy.y(), Vector3d::UnitY()) * AngleAxisd(rpy.x(), Vector3d::UnitX());
    return joinNumbers({q.w(), q.x(), q.y(), q.z()});
}

filesystem::path frameworkRoot() {
    const char* root = std::getenv("FRAMEWORK_PATH") ? std::getenv("FRAMEWORK_PATH") : std::getenv("PIXI_PROJECT_ROOT");
    return root ? filesystem::path(root) : filesystem::path();
}

}  // namespace

void SceneParser::parseEnvironment(const YAML::Node& environmentNode) {
    EnvironmentSpec& env = scene.environment;
    env.enabled = true;

    if (const YAML::Node& floorNode = environmentNode["floor"]) {
        if (floorNode["size"]) {
            if (!floorNode["size"].IsSequence() || floorNode["size"].size() != 2)
                throw runtime_error("environment.floor.size must be [width, length].");
            env.floorSize = Vector2d(floorNode["size"][0].as<double>(), floorNode["size"][1].as<double>());
        }
        if (floorNode["center"]) {
            if (!floorNode["center"].IsSequence() || floorNode["center"].size() != 2)
                throw runtime_error("environment.floor.center must be [x, y].");
            env.floorCenter = Vector2d(floorNode["center"][0].as<double>(), floorNode["center"][1].as<double>());
        }
        env.squareSize = floorNode["square"].as<double>(env.squareSize);
        env.rgb1 = readVector3(floorNode["rgb1"], env.rgb1);
        env.rgb2 = readVector3(floorNode["rgb2"], env.rgb2);
        if (env.squareSize <= 0.0 || env.floorSize.x() <= 0.0 || env.floorSize.y() <= 0.0)
            throw runtime_error("environment.floor size and square must be positive.");
    }

    if (const YAML::Node& objectsNode = environmentNode["objects"]) {
        if (!objectsNode.IsSequence())
            throw runtime_error("environment.objects must be a sequence.");
        int index = 0;
        for (const YAML::Node& objectNode : objectsNode) {
            EnvironmentObjectSpec object;
            object.name = objectNode["name"] ? objectNode["name"].as<string>() : ("object_" + to_string(index));
            object.position = readVector3(objectNode["position"], object.position);
            object.orientation = readVector3(objectNode["orientation"], object.orientation);
            object.dynamic = objectNode["dynamic"].as<bool>(false);

            if (const YAML::Node& modelNode = objectNode["model"]) {
                // An object model from the library: its geometry is fixed, the scene only places it.
                if (objectNode["parts"] || objectNode["mesh"] || objectNode["type"])
                    throw runtime_error("environment object '" + object.name + "': 'model' cannot be combined with 'mesh', 'type' or 'parts'.");
                const ObjectModelSpec& model = loadObjectModel(modelNode.as<string>());
                object.geoms = model.geoms;
                object.mass = objectNode["mass"].as<double>(model.mass);
            } else {
                object.mass = objectNode["mass"].as<double>(0.0);
                // Object-level rgba / collision / scale are the defaults of its geoms.
                const EnvironmentGeomSpec defaults = parseEnvironmentGeom(objectNode, EnvironmentGeomSpec(), object.name, false, false);
                if (const YAML::Node& partsNode = objectNode["parts"]) {
                    if (!partsNode.IsSequence() || partsNode.size() == 0)
                        throw runtime_error("environment object '" + object.name + "': 'parts' must be a non-empty sequence.");
                    for (const YAML::Node& partNode : partsNode)
                        object.geoms.push_back(parseEnvironmentGeom(partNode, defaults, object.name, true, true));
                } else {
                    object.geoms.push_back(parseEnvironmentGeom(objectNode, defaults, object.name, true, false));
                }
            }

            if (object.dynamic) {
                if (object.mass <= 0.0)
                    throw runtime_error("environment object '" + object.name + "' is dynamic and needs a positive 'mass'.");
                if (std::none_of(object.geoms.begin(), object.geoms.end(), [](const EnvironmentGeomSpec& g) { return g.role != GeomRole::Visual; }))
                    throw runtime_error("environment object '" + object.name + "' is dynamic but has no collision geometry.");
            }
            env.objects.push_back(object);
            ++index;
        }
    }
}

// Mesh paths are looked up, in order: as given if absolute; in the framework's sim meshes
// (FRAMEWORK_PATH / PIXI_PROJECT_ROOT + src/app/sim/meshes), so scenes and their assets can live in
// maximus; in circus' own resources/meshes.
string SceneParser::resolveMeshPath(const string& mesh) {
    const filesystem::path meshPath(mesh);
    if (meshPath.is_absolute()) {
        if (!filesystem::exists(meshPath))
            throw runtime_error("Mesh file does not exist: " + mesh);
        return meshPath.string();
    }

    if (const filesystem::path root = frameworkRoot(); !root.empty()) {
        const filesystem::path frameworkMesh = root / "src" / "app" / "sim" / "meshes" / meshPath;
        if (filesystem::exists(frameworkMesh))
            return frameworkMesh.string();
    }

    const filesystem::path circusMesh = filesystem::path(PROJECT_ROOT) / "resources" / "meshes" / meshPath;
    if (filesystem::exists(circusMesh))
        return circusMesh.string();

    throw runtime_error("Mesh file not found: " + mesh + " (looked in the framework's src/app/sim/meshes and circus' resources/meshes)");
}

// Object models are looked up in the framework's src/app/sim/objects, then in circus' resources/objects.
filesystem::path SceneParser::resolveObjectModelDir(const string& name) {
    vector<filesystem::path> libraries;
    if (const filesystem::path root = frameworkRoot(); !root.empty())
        libraries.push_back(root / "src" / "app" / "sim" / "objects");
    libraries.push_back(filesystem::path(PROJECT_ROOT) / "resources" / "objects");

    for (const filesystem::path& library : libraries) {
        if (filesystem::exists(library / name / "model.yaml"))
            return library / name;
    }
    throw runtime_error("Object model '" + name + "' not found (looked for <name>/model.yaml in the framework's src/app/sim/objects and circus' resources/objects)");
}

const ObjectModelSpec& SceneParser::loadObjectModel(const string& name) {
    if (auto it = objectModels.find(name); it != objectModels.end())
        return it->second;

    ObjectModelSpec model;
    model.name = name;
    const filesystem::path dir = resolveObjectModelDir(name);
    model.directory = dir.string();
    const YAML::Node root = YAML::LoadFile((dir / "model.yaml").string());
    const string context = "object model '" + name + "'";

    model.mass = root["mass"].as<double>(model.mass);
    for (const auto& [key, role] : {pair<const char*, GeomRole>{"visual", GeomRole::Visual}, {"collision", GeomRole::Collision}}) {
        const YAML::Node& list = root[key];
        if (!list)
            continue;
        if (!list.IsSequence())
            throw runtime_error(context + ": '" + key + "' must be a sequence.");
        EnvironmentGeomSpec defaults;
        defaults.role = role;
        for (const YAML::Node& geomNode : list) {
            EnvironmentGeomSpec geom = parseEnvironmentGeom(geomNode, defaults, context, true, true, dir);
            geom.role = role;  // the list decides, not a 'collision' key
            model.geoms.push_back(geom);
        }
    }
    if (std::none_of(model.geoms.begin(), model.geoms.end(), [](const EnvironmentGeomSpec& g) { return g.role == GeomRole::Visual; }))
        throw runtime_error(context + " has no visual geometry.");

    return objectModels.emplace(name, std::move(model)).first->second;
}

// Reads one geom. Mesh and texture paths are relative to baseDir when given (object models), otherwise
// they are resolved like scene meshes (see resolveMeshPath).
EnvironmentGeomSpec SceneParser::parseEnvironmentGeom(const YAML::Node& node, const EnvironmentGeomSpec& defaults, const string& objectName,
                                                      bool requireShape, bool readPose, const filesystem::path& baseDir) {
    EnvironmentGeomSpec geom = defaults;
    auto resolveFile = [&](const string& file) {
        if (baseDir.empty())
            return resolveMeshPath(file);
        const filesystem::path path = baseDir / file;
        if (!filesystem::exists(path))
            throw runtime_error(objectName + ": file not found: " + path.string());
        return path.string();
    };

    if (requireShape) {
        if (node["mesh"]) {
            geom.type = "mesh";
            geom.mesh = resolveFile(node["mesh"].as<string>());
        } else if (node["type"]) {
            geom.type = node["type"].as<string>();
            if (geom.type != "box" && geom.type != "cylinder" && geom.type != "sphere" && geom.type != "capsule")
                throw runtime_error(objectName + ": unsupported type '" + geom.type + "' (use mesh, box, cylinder, sphere or capsule).");
            const YAML::Node& sizeNode = node["size"];
            const size_t expected = geom.type == "box" ? 3 : geom.type == "sphere" ? 1 : 2;
            if (!sizeNode || !sizeNode.IsSequence() || sizeNode.size() != expected)
                throw runtime_error(objectName + ": a " + geom.type + " needs a 'size' of " + to_string(expected) + " numbers.");
            geom.size = Vector3d::Zero();
            for (size_t i = 0; i < expected; ++i) {
                geom.size[i] = sizeNode[i].as<double>();
                if (geom.size[i] <= 0.0)
                    throw runtime_error(objectName + ": sizes must be positive.");
            }
        } else {
            throw runtime_error(objectName + " needs a 'model', a 'mesh', a 'type' or a list of 'parts'.");
        }
    }

    if (readPose) {
        geom.position = readVector3(node["position"], geom.position);
        geom.orientation = readVector3(node["orientation"], geom.orientation);
    }
    if (node["scale"] && node["scale"].IsScalar()) {
        geom.scale = Vector3d::Constant(node["scale"].as<double>());
    } else {
        geom.scale = readVector3(node["scale"], geom.scale);
    }
    if (const YAML::Node& rgbaNode = node["rgba"]) {
        if (!rgbaNode.IsSequence() || rgbaNode.size() != 4)
            throw runtime_error(objectName + ": rgba must be [r, g, b, a].");
        geom.rgba = Vector4d(rgbaNode[0].as<double>(), rgbaNode[1].as<double>(), rgbaNode[2].as<double>(), rgbaNode[3].as<double>());
    }
    if (const YAML::Node& textureNode = node["texture"]) {
        geom.texture = resolveFile(textureNode.as<string>());
        if (filesystem::path(geom.texture).extension() != ".png")
            throw runtime_error(objectName + ": textures must be PNG files: " + geom.texture);
    }
    if (node["collision"] && !node["collision"].as<bool>())
        geom.role = GeomRole::Visual;
    return geom;
}

void SceneParser::addEnvironmentToMuJoCo(xml_node& mujoco) {
    const EnvironmentSpec& env = scene.environment;

    xml_node asset = mujoco.append_child("asset");

    // One period of MuJoCo's builtin checker texture holds 2x2 squares.
    xml_node floorTex = asset.append_child("texture");
    floorTex.append_attribute("name") = "env_floor_tex";
    floorTex.append_attribute("type") = "2d";
    floorTex.append_attribute("builtin") = "checker";
    floorTex.append_attribute("rgb1") = joinNumbers({env.rgb1.x(), env.rgb1.y(), env.rgb1.z()}).c_str();
    floorTex.append_attribute("rgb2") = joinNumbers({env.rgb2.x(), env.rgb2.y(), env.rgb2.z()}).c_str();
    floorTex.append_attribute("width") = "512";
    floorTex.append_attribute("height") = "512";

    xml_node floorMat = asset.append_child("material");
    floorMat.append_attribute("name") = "env_floor_mat";
    floorMat.append_attribute("texture") = "env_floor_tex";
    floorMat.append_attribute("texrepeat") = joinNumbers({env.floorSize.x() / (2.0 * env.squareSize), env.floorSize.y() / (2.0 * env.squareSize)}).c_str();
    floorMat.append_attribute("reflectance") = "0.1";

    // Meshes and textures are shared: an asset per distinct file (and scale), however many objects use it.
    unordered_map<string, string> meshAssets, materialAssets;
    auto meshAsset = [&](const EnvironmentGeomSpec& geom) {
        const string key = geom.mesh + "|" + joinNumbers({geom.scale.x(), geom.scale.y(), geom.scale.z()});
        if (auto it = meshAssets.find(key); it != meshAssets.end())
            return it->second;
        const string name = "env_mesh_" + to_string(meshAssets.size());
        xml_node mesh = asset.append_child("mesh");
        mesh.append_attribute("name") = name.c_str();
        mesh.append_attribute("file") = geom.mesh.c_str();
        mesh.append_attribute("scale") = joinNumbers({geom.scale.x(), geom.scale.y(), geom.scale.z()}).c_str();
        // Visual meshes are often open surfaces (no volume): give them shell inertia so they compile.
        if (geom.role == GeomRole::Visual)
            mesh.append_attribute("inertia") = "shell";
        return meshAssets[key] = name;
    };
    auto materialAsset = [&](const string& texture) {
        if (auto it = materialAssets.find(texture); it != materialAssets.end())
            return it->second;
        const string id = to_string(materialAssets.size());
        xml_node tex = asset.append_child("texture");
        tex.append_attribute("name") = ("env_tex_" + id).c_str();
        tex.append_attribute("type") = "2d";
        tex.append_attribute("file") = texture.c_str();
        xml_node mat = asset.append_child("material");
        mat.append_attribute("name") = ("env_mat_" + id).c_str();
        mat.append_attribute("texture") = ("env_tex_" + id).c_str();
        return materialAssets[texture] = "env_mat_" + id;
    };

    xml_node worldbody = mujoco.append_child("worldbody");

    xml_node floor = worldbody.append_child("geom");
    floor.append_attribute("name") = "env_floor";
    floor.append_attribute("type") = "plane";
    floor.append_attribute("pos") = joinNumbers({env.floorCenter.x(), env.floorCenter.y(), 0.0}).c_str();
    floor.append_attribute("size") = joinNumbers({env.floorSize.x() / 2.0, env.floorSize.y() / 2.0, 0.05}).c_str();
    floor.append_attribute("material") = "env_floor_mat";
    floor.append_attribute("friction") = "1 0.005 0.0001";

    // Geom groups: 0 = visual and collision, 1 = visual only, 3 = collision only (hidden by default).
    // Static objects are bodies without joints, i.e. welded to the world; dynamic ones get a free joint.
    for (const EnvironmentObjectSpec& object : env.objects) {
        xml_node body = worldbody.append_child("body");
        body.append_attribute("name") = object.name.c_str();
        body.append_attribute("pos") = joinNumbers({object.position.x(), object.position.y(), object.position.z()}).c_str();
        body.append_attribute("quat") = rpyToQuat(object.orientation).c_str();
        if (object.dynamic) {
            xml_node joint = body.append_child("freejoint");
            joint.append_attribute("name") = (object.name + "_freejoint").c_str();
        }

        const long colliding = std::count_if(object.geoms.begin(), object.geoms.end(), [](const EnvironmentGeomSpec& g) { return g.role != GeomRole::Visual; });

        for (size_t i = 0; i < object.geoms.size(); ++i) {
            const EnvironmentGeomSpec& spec = object.geoms[i];
            xml_node geom = body.append_child("geom");
            // A geom is named <object>_geom when the object has a single geom, <object>_geom_<i> otherwise.
            geom.append_attribute("name") = (object.geoms.size() == 1 ? object.name + "_geom" : object.name + "_geom_" + to_string(i)).c_str();
            geom.append_attribute("type") = spec.type.c_str();
            if (spec.type == "mesh") {
                geom.append_attribute("mesh") = meshAsset(spec).c_str();
            } else if (spec.type == "box") {
                geom.append_attribute("size") = joinNumbers({spec.size.x() / 2.0, spec.size.y() / 2.0, spec.size.z() / 2.0}).c_str();
            } else if (spec.type == "sphere") {
                geom.append_attribute("size") = joinNumbers({spec.size.x()}).c_str();
            } else {  // cylinder, capsule: [radius, height]
                geom.append_attribute("size") = joinNumbers({spec.size.x(), spec.size.y() / 2.0}).c_str();
            }
            if (!spec.position.isZero())
                geom.append_attribute("pos") = joinNumbers({spec.position.x(), spec.position.y(), spec.position.z()}).c_str();
            if (!spec.orientation.isZero())
                geom.append_attribute("quat") = rpyToQuat(spec.orientation).c_str();

            switch (spec.role) {
                case GeomRole::VisualAndCollision:
                    geom.append_attribute("group") = "0";
                    break;
                case GeomRole::Visual:
                    geom.append_attribute("group") = "1";
                    geom.append_attribute("contype") = "0";
                    geom.append_attribute("conaffinity") = "0";
                    break;
                case GeomRole::Collision:
                    geom.append_attribute("group") = "3";
                    break;
            }
            if (spec.role != GeomRole::Collision && !spec.texture.empty())
                geom.append_attribute("material") = materialAsset(spec.texture).c_str();
            else if (spec.role == GeomRole::Collision)
                geom.append_attribute("rgba") = "0.2 0.6 1.0 0.4";
            else
                geom.append_attribute("rgba") = joinNumbers({spec.rgba[0], spec.rgba[1], spec.rgba[2], spec.rgba[3]}).c_str();

            if (object.dynamic) {
                // The mass sits on the colliding geoms; visuals weigh nothing.
                geom.append_attribute("mass") = joinNumbers({spec.role == GeomRole::Visual ? 0.0 : object.mass / static_cast<double>(colliding)}).c_str();
                if (spec.role != GeomRole::Visual) {
                    // Torsional friction keeps small objects from spinning in a grasp
                    geom.append_attribute("condim") = "4";
                    geom.append_attribute("friction") = "1 0.01 0.0001";
                }
            }
        }
    }
}

}  // namespace spqr
