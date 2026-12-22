#pragma once

#include <mujoco/mujoco.h>

#include <Eigen/Eigen>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "sensors/Pose.h"
#include "sensors/Sensor.h"
namespace spqr {

// Trivially-copyable snapshot of Oracle's values, for publishing over shared
// memory. teammatesLocalPositions/opponentsLocalPositions are runtime-varying,
// string-keyed maps (however many robots are currently on the field) -- not
// trivially copyable as-is, so this bounds them to a fixed max squad size
// instead of serializing: still plain memcpy, at the cost of a fixed capacity.
struct OracleData {
        static constexpr size_t kMaxTeammates = 6;
        static constexpr size_t kMaxOpponents = 6;
        static constexpr size_t kNumGoalPosts = 4;

        struct Entry {
                char name[32] = {};
                double position[3] = {};
        };

        double ballPosition[3] = {};
        double ballVelocity[3] = {};  // [m/s] in the robot frame on the ground, see globalToLocalPosition
        Entry teammates[kMaxTeammates] = {};
        uint32_t teammateCount = 0;
        Entry opponents[kMaxOpponents] = {};
        uint32_t opponentCount = 0;
        Entry goalPosts[kNumGoalPosts] = {};
        uint32_t goalPostCount = 0;
};

// L'oracle is defined as a sensor that provides the ground truth about the world.
// It should contain information about the position of the ball, robots, obstacles, ...
// It can contain also the information their velocities, ...
class Oracle : public Sensor {
    public:
        Oracle(mjModel* mujModel, mjData* mujData, std::string robotName, Pose* robotPose)
            : mujModel(mujModel), mujData(mujData), robotName(robotName), robotPose(robotPose) {
            size_t pos = robotName.find('_');
            teamName = robotName.substr(0, pos);

            // Scenes without a ball (e.g. a general environment) leave the ball fields at -1.
            ballId = mj_name2id(mujModel, mjOBJ_BODY, "ball");
            if (ballId >= 0) {
                ballAdr = mujModel->body_jntadr[ballId];
                ballPosAdr = mujModel->jnt_qposadr[ballAdr];
                ballVelAdr = mujModel->jnt_dofadr[ballAdr];
            }

            // AGGIUNGERE TUTTI I CAMPI CHE CI INTERESSANO SAPERE COME ORACLE
            discoverOtherRobotSensors();
        }

        void doUpdate() override {
            // Update local ball position
            updateBallPosition();

            // Update all other robots' local positions
            updateTeammatesLocalPositions();
            updateOpponentsLocalPositions();
            updateGoalPostsLocalPositions();
        }

        msgpack::object doSerialize(msgpack::zone& z) override {
            // Serialize ball position
            std::vector<double> ball_pos = {ballPosition(0), ballPosition(1), ballPosition(2)};
            std::map<std::string, msgpack::object> oracle_data;
            oracle_data["ball_position"] = msgpack::object(ball_pos, z);
            oracle_data["ball_velocity"] = msgpack::object(std::vector<double>{ballVelocity(0), ballVelocity(1), ballVelocity(2)}, z);

            // Serialize teammates' positions
            std::map<std::string, msgpack::object> teammates_data;
            for (const auto& [robotName, robotLocalPos] : teammatesLocalPositions) {
                std::vector<double> robot_pos = {robotLocalPos(0), robotLocalPos(1), robotLocalPos(2)};
                teammates_data[robotName] = msgpack::object(robot_pos, z);
            }

            // Serialize opponents' positions
            std::map<std::string, msgpack::object> opponents_data;
            for (const auto& [robotName, robotLocalPos] : opponentsLocalPositions) {
                std::vector<double> robot_pos = {robotLocalPos(0), robotLocalPos(1), robotLocalPos(2)};
                opponents_data[robotName] = msgpack::object(robot_pos, z);
            }

            // Serialize goal posts' positions
            std::map<std::string, msgpack::object> goal_posts_data;
            for (const auto& [postName, postLocalPos] : goalPostsLocalPositions) {
                std::vector<double> post_pos = {postLocalPos(0), postLocalPos(1), postLocalPos(2)};
                goal_posts_data[postName] = msgpack::object(post_pos, z);
            }

            oracle_data["teammates_positions"] = msgpack::object(teammates_data, z);
            oracle_data["opponents_positions"] = msgpack::object(opponents_data, z);
            oracle_data["goal_posts_positions"] = msgpack::object(goal_posts_data, z);

            return msgpack::object(oracle_data, z);
        }

        static void fillEntry_(OracleData::Entry& entry, const std::string& name, const Eigen::Vector3d& pos) {
            std::strncpy(entry.name, name.c_str(), sizeof(entry.name) - 1);
            for (int i = 0; i < 3; ++i) {
                entry.position[i] = pos(i);
            }
        }

        OracleData toSharedState() const {
            OracleData data;
            for (int i = 0; i < 3; ++i) {
                data.ballPosition[i] = ballPosition(i);
                data.ballVelocity[i] = ballVelocity(i);
            }

            for (const auto& [teammateName, localPos] : teammatesLocalPositions) {
                if (data.teammateCount >= OracleData::kMaxTeammates)
                    break;
                fillEntry_(data.teammates[data.teammateCount++], teammateName, localPos);
            }

            for (const auto& [opponentName, localPos] : opponentsLocalPositions) {
                if (data.opponentCount >= OracleData::kMaxOpponents)
                    break;
                fillEntry_(data.opponents[data.opponentCount++], opponentName, localPos);
            }

            for (const auto& [postName, localPos] : goalPostsLocalPositions) {
                if (data.goalPostCount >= OracleData::kNumGoalPosts)
                    break;
                fillEntry_(data.goalPosts[data.goalPostCount++], postName, localPos);
            }

            return data;
        }

        Eigen::Vector3d getBallPosition() const {
            return ballPosition;
        }

        /**
         * @brief Get the local position of another robot
         *
         * @param robotName The name of the robot
         * @return The position of the robot in the local frame, or nullopt if not found
         */
        std::optional<Eigen::Vector3d> getTeammatePosition(const std::string& robotName) const {
            auto it = teammatesLocalPositions.find(robotName);
            if (it != teammatesLocalPositions.end()) {
                return it->second;
            }
            return std::nullopt;
        }

        /**
         * @brief Get all other robots' positions in local frame
         *
         * @return Map of robot names to their local positions
         */
        const std::map<std::string, Eigen::Vector3d>& getAllTeammatesLocalPositions() const {
            return teammatesLocalPositions;
        }

        const std::map<std::string, Eigen::Vector3d>& getGoalPostsLocalPositions() const {
            return goalPostsLocalPositions;
        }

    private:
        /**
         * @brief A world position in the robot's frame on the ground, the one the framework uses: origin under the
         * trunk, x forward, rotated by the trunk's yaw alone, z the height from the ground.
         *
         * Not the trunk's own frame: its roll and pitch while walking, about 1 m above the ground, would move
         * whatever it sees by centimetres (h * sin(angle)), and the framework, which places the robot frame on the
         * field with x, y and yaw alone, would see the world shake.
         *
         * @param globalPosition The position in the world frame (x, y, z).
         * @param robot The pose of the robot's trunk.
         * @return The position in the robot's frame on the ground.
         */
        static Eigen::Vector3d globalToLocalPosition(const Eigen::Vector3d& globalPosition, const Pose& robot) {
            Eigen::Vector3d offset = globalPosition - robot.getPosition();
            offset.z() = globalPosition.z();
            return globalToLocalVector(offset, robot);
        }

        /**
         * @brief A world vector (e.g. a velocity) turned to the axes of the robot's frame on the ground: rotated by
         * the trunk's yaw alone, z unchanged.
         */
        static Eigen::Vector3d globalToLocalVector(const Eigen::Vector3d& globalVector, const Pose& robot) {
            const Eigen::Matrix3d rotation = robot.getRotationMatrix();
            const Eigen::Vector2d local = Eigen::Rotation2Dd(-std::atan2(rotation(1, 0), rotation(0, 0))) * globalVector.head<2>();
            return {local.x(), local.y(), globalVector.z()};
        }

        void discoverOtherRobotSensors() {
            // Scan all sensors in MuJoCo to find position sensors of other robots
            for (int i = 0; i < mujModel->nsensor; i++) {
                const char* sensorName = mj_id2name(mujModel, mjOBJ_SENSOR, i);
                if (!sensorName)
                    continue;

                std::string sName(sensorName);

                // Look for position sensors (assuming naming convention: {robotName}_position)
                size_t pos = sName.rfind("_position");
                if (pos != std::string::npos) {
                    std::string extractedRobotName = sName.substr(0, pos);

                    // Skip if it's the current robot
                    if (extractedRobotName == robotName) {
                        continue;
                    }

                    // Store the sensor address for this robot
                    int positionAdr = mujModel->sensor_adr[i];

                    size_t pos = extractedRobotName.find('_');
                    std::string extractedRobotTeamName = extractedRobotName.substr(0, pos);

                    if (extractedRobotTeamName == teamName) {
                        teammatesSensorAddrs[extractedRobotName] = positionAdr;
                    } else {
                        opponentsSensorAddrs[extractedRobotName] = positionAdr;
                    }
                }
            }
        }

        void updateBallPosition() {
            if (ballId < 0) {
                ballPosition = Eigen::Vector3d::Zero();
                ballVelocity = Eigen::Vector3d::Zero();
                return;
            }
            Eigen::Vector3d ballPosGlobal = Eigen::Vector3d(Eigen::Map<const Eigen::Vector3d>(mujData->qpos + ballPosAdr));
            ballPosition = globalToLocalPosition(ballPosGlobal, *robotPose);
            // The free joint's linear velocity is in the world frame: the ball's own motion, turned to the robot's axes
            ballVelocity = globalToLocalVector(Eigen::Map<const Eigen::Vector3d>(mujData->qvel + ballVelAdr), *robotPose);
        }

        /**
         * @brief Update positions of all other robots in local frame
         *
         * Iterates through all robots in the world (except the current one) and converts
         * their global positions to local coordinates relative to this robot's pose.
         */
        void updateTeammatesLocalPositions() {
            teammatesLocalPositions.clear();

            // Get positions of other robots using their sensor data
            for (const auto& [teammateName, sensorAdr] : teammatesSensorAddrs) {
                // Read position from sensor data (3D vector)
                Eigen::Vector3d robotGlobalPos = Eigen::Vector3d(Eigen::Map<const Eigen::Vector3d>(mujData->sensordata + sensorAdr));

                // Convert to local frame
                Eigen::Vector3d robotLocalPos = globalToLocalPosition(robotGlobalPos, *robotPose);

                teammatesLocalPositions[teammateName] = robotLocalPos;
            }
        }

        void updateOpponentsLocalPositions() {
            opponentsLocalPositions.clear();

            // Get positions of other robots using their sensor data
            for (const auto& [opponentName, sensorAdr] : opponentsSensorAddrs) {
                // Read position from sensor data (3D vector)
                Eigen::Vector3d robotGlobalPos = Eigen::Vector3d(Eigen::Map<const Eigen::Vector3d>(mujData->sensordata + sensorAdr));

                // Convert to local frame
                Eigen::Vector3d robotLocalPos = globalToLocalPosition(robotGlobalPos, *robotPose);

                opponentsLocalPositions[opponentName] = robotLocalPos;
            }
        }

        void updateGoalPostsLocalPositions() {
            goalPostsLocalPositions.clear();

            for (const auto& postName : goalPostNames) {
                int geomId = mj_name2id(mujModel, mjOBJ_GEOM, postName.c_str());
                if (geomId < 0) {
                    continue;
                }

                // Get global position from xpos (geom positions in world frame)
                // For geoms, xpos is indexed by geom ID
                Eigen::Vector3d goalPostGlobalPos(mujData->geom_xpos[geomId * 3 + 0], mujData->geom_xpos[geomId * 3 + 1],
                                                  mujData->geom_xpos[geomId * 3 + 2]);

                // Convert to local frame
                Eigen::Vector3d goalPostLocalPos = globalToLocalPosition(goalPostGlobalPos, *robotPose);

                goalPostsLocalPositions[postName] = goalPostLocalPos;
            }
        }

        Eigen::Vector3d ballPosition;
        Eigen::Vector3d ballVelocity = Eigen::Vector3d::Zero();
        int ballId = -1, ballAdr = -1, ballPosAdr = -1, ballVelAdr = -1;

        mjModel* mujModel;
        mjData* mujData;
        std::string robotName;
        std::string teamName;
        Pose* robotPose;
        std::map<std::string, Eigen::Vector3d> teammatesLocalPositions;
        std::map<std::string, Eigen::Vector3d> opponentsLocalPositions;
        std::map<std::string, Eigen::Vector3d> goalPostsLocalPositions;

        std::map<std::string, int> teammatesSensorAddrs;  // robotName -> sensorAdr
        std::map<std::string, int> opponentsSensorAddrs;  // robotName -> sensorAdr
        std::vector<std::string> goalPostNames = {
            "left_goal_left_post",
            "left_goal_right_post",
            "right_goal_left_post",
            "right_goal_right_post",
        };
};
}  // namespace spqr
