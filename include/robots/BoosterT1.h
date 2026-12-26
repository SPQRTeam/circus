#pragma once

#include <mujoco/mujoco.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/types.h>
#include <yaml-cpp/node/node.h>
#include <yaml-cpp/yaml.h>

#include <Eigen/Eigen>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <msgpack.hpp>
#include <msgpack/v3/object_fwd_decl.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "MujocoContext.h"
#include "ipc/SharedMemoryReader.h"
#include "ipc/SharedMemoryWriter.h"
#include "robots/Robot.h"
#include "sensors/Camera.h"
#include "sensors/CameraInfo.h"
#include "sensors/GroundRelativePosition.h"
#include "sensors/Imu.h"
#include "sensors/Joint.h"
#include "sensors/Oracle.h"
#include "sensors/Pose.h"

#define MAX_MSG_SIZE 1048576  // 1MB
namespace spqr {

class Team;  // Forward declaration

constexpr size_t kBoosterT1JointCount = 23;

// Per-tick shared-memory payload: everything BoosterT1's packMessage() sends
// over the socket (minus robot_name, which the shared-memory file path already
// encodes), bundled into one trivially-copyable struct so a reader sees all
// fields from the same tick atomically (one SharedMemoryWriter -> one seq).
struct BoosterT1SharedState {
        PoseData pose;
        ImuData imu;
        JointState<kBoosterT1JointCount> joints;
        OracleData oracle;
        GroundRelativePositionData headPose;
        CameraInfoData cameraInfo;
        double simTime;
};

// Identifies this exact state layout. Shared memory carries no schema, so a
// reader that opened another robot type's segment would otherwise just
// reinterpret the bytes; checking this first turns that into a clean failure.
constexpr uint32_t kBoosterT1SchemaId = 0xB0057E71;

struct BoosterT1StateMeta {
        uint32_t schema_id = kBoosterT1SchemaId;
        uint32_t state_bytes = static_cast<uint32_t>(sizeof(BoosterT1SharedState));
};

// Identifies the image segment's layout, separately from the state segment's
// kBoosterT1SchemaId above -- state and camera frames now publish on their own
// segments (state every physics substep, images once per control step; see
// SimulationThread::run()), so each needs its own schema/meta pair.
constexpr uint32_t kBoosterT1ImageSchemaId = 0xB0057E75;  // slot: rgb, depth, simulation time (see Camera::copyNewFrames)

// Describes the camera frames that ride in the image segment, in the order
// sendMessageSHM() writes them. Per-robot by design: another robot type
// declares its own <Robot>ImageMeta with however many streams it actually has
// (the mechanism is generic; only the payload is robot-specific). If a robot
// ever needs a stream count that varies at runtime, bound it the way
// OracleData bounds teammates: a fixed-capacity array plus a count.
struct BoosterT1ImageMeta {
        uint32_t schema_id = kBoosterT1ImageSchemaId;
        ImageMeta rgb;
        ImageMeta depth;
};

class BoosterT1 : public Robot {
    public:
        Pose* pose = nullptr;
        GroundRelativePosition* headPose = nullptr;
        Imu* imu = nullptr;
        Joints* joints = nullptr;
        Oracle* oracle = nullptr;
        Camera* camera = nullptr;  // RGB and aligned depth
        CameraInfo* rgbCameraInfo = nullptr;

        BoosterT1(const std::string& name, const std::string& type, uint8_t number, const Eigen::Vector3d& initPosition,
                  const Eigen::Vector3d& initOrientation, const std::string& colorName, const std::shared_ptr<Team>& team)
            : Robot(name, type, number, initPosition, initOrientation, colorName, team),
              joint_map{{JointValue::HEAD_YAW, name + "_AAHead_yaw"},
                        {JointValue::HEAD_PITCH, name + "_Head_pitch"},
                        {JointValue::SHOULDER_LEFT_PITCH, name + "_Left_Shoulder_Pitch"},
                        {JointValue::SHOULDER_LEFT_ROLL, name + "_Left_Shoulder_Roll"},
                        {JointValue::ELBOW_LEFT_PITCH, name + "_Left_Elbow_Pitch"},
                        {JointValue::ELBOW_LEFT_YAW, name + "_Left_Elbow_Yaw"},
                        {JointValue::SHOULDER_RIGHT_PITCH, name + "_Right_Shoulder_Pitch"},
                        {JointValue::SHOULDER_RIGHT_ROLL, name + "_Right_Shoulder_Roll"},
                        {JointValue::ELBOW_RIGHT_PITCH, name + "_Right_Elbow_Pitch"},
                        {JointValue::ELBOW_RIGHT_YAW, name + "_Right_Elbow_Yaw"},
                        {JointValue::WAIST, name + "_Waist"},
                        {JointValue::HIP_LEFT_PITCH, name + "_Left_Hip_Pitch"},
                        {JointValue::HIP_LEFT_ROLL, name + "_Left_Hip_Roll"},
                        {JointValue::HIP_LEFT_YAW, name + "_Left_Hip_Yaw"},
                        {JointValue::KNEE_LEFT_PITCH, name + "_Left_Knee_Pitch"},
                        {JointValue::ANKLE_LEFT_PITCH, name + "_Left_Ankle_Pitch"},
                        {JointValue::ANKLE_LEFT_ROLL, name + "_Left_Ankle_Roll"},
                        {JointValue::HIP_RIGHT_PITCH, name + "_Right_Hip_Pitch"},
                        {JointValue::HIP_RIGHT_ROLL, name + "_Right_Hip_Roll"},
                        {JointValue::HIP_RIGHT_YAW, name + "_Right_Hip_Yaw"},
                        {JointValue::KNEE_RIGHT_PITCH, name + "_Right_Knee_Pitch"},
                        {JointValue::ANKLE_RIGHT_PITCH, name + "_Right_Ankle_Pitch"},
                        {JointValue::ANKLE_RIGHT_ROLL, name + "_Right_Ankle_Roll"}} {}

        void bindMujoco(MujocoContext* mujCtx, std::string connectMode_) override {
            mujData_ = mujCtx->data;
            pose = new Pose(mujCtx->model, mujCtx->data, (name + "_position").c_str(), (name + "_orientation").c_str());
            // The head pose is the one booster-motion publishes on the real robot: a fixed point of the
            // head link H2 (head_pose_site in the model). maximus adds the camera-to-head extrinsics on top of it.
            headPose = new GroundRelativePosition(mujCtx->model, mujCtx->data, (name + "_head_pose_site").c_str(),
                                                  GroundRelativePosition::TargetType::Site, pose);
            imu = new Imu(mujCtx->model, mujCtx->data, (name + "_linear-acceleration").c_str(), (name + "_angular-velocity").c_str());
            joints = new Joints(mujCtx->model, mujCtx->data, joint_map);

            // Standing straight with the arms down, as the robots hold them: at zero they are straight out to the sides
            joints->set_position({{JointValue::HEAD_YAW, 0},
                                  {JointValue::HEAD_PITCH, 0},
                                  {JointValue::SHOULDER_LEFT_PITCH, 0},
                                  {JointValue::SHOULDER_LEFT_ROLL, -1.3},
                                  {JointValue::ELBOW_LEFT_PITCH, 0},
                                  {JointValue::ELBOW_LEFT_YAW, 0},
                                  {JointValue::SHOULDER_RIGHT_PITCH, 0},
                                  {JointValue::SHOULDER_RIGHT_ROLL, 1.3},
                                  {JointValue::ELBOW_RIGHT_PITCH, 0},
                                  {JointValue::ELBOW_RIGHT_YAW, 0},
                                  {JointValue::WAIST, 0},
                                  {JointValue::HIP_LEFT_PITCH, 0},
                                  {JointValue::HIP_LEFT_ROLL, 0},
                                  {JointValue::HIP_LEFT_YAW, 0},
                                  {JointValue::KNEE_LEFT_PITCH, 0},
                                  {JointValue::ANKLE_LEFT_PITCH, 0},
                                  {JointValue::ANKLE_LEFT_ROLL, 0},
                                  {JointValue::HIP_RIGHT_PITCH, 0},
                                  {JointValue::HIP_RIGHT_ROLL, 0},
                                  {JointValue::HIP_RIGHT_YAW, 0},
                                  {JointValue::KNEE_RIGHT_PITCH, 0},
                                  {JointValue::ANKLE_RIGHT_PITCH, 0},
                                  {JointValue::ANKLE_RIGHT_ROLL, 0}});

            // As the RealSense D455 of the real T1: rgb8 colour and depth in millimetres, aligned to it
            camera = new Camera(mujCtx, name + "_rgb_cam", "rgb8", "16UC1");
            rgbCameraInfo = new CameraInfo(mujCtx->model, (name + "_rgb_cam").c_str());
            // Create Oracle with the pose and all robots
            oracle = new Oracle(mujCtx->model, mujCtx->data, name, pose);

            if (connectMode_ == "shm") {
                imageBuffer_.resize(camera->framesBytes());

                // Configuration of shm channels
                image_writer_.configure(image_shm_path, imageBuffer_.size(),
                                        BoosterT1ImageMeta{kBoosterT1ImageSchemaId, camera->rgbMeta(), camera->depthMeta()});
                state_writer_.configure(send_shm_path, sizeof(BoosterT1SharedState), BoosterT1StateMeta{});
                command_reader_.configure(receive_shm_path);
            }
        }

        void receiveMessageSocket(const std::map<std::string, msgpack::object>& message) override {
            auto it = message.find("joint_torques");
            if (it == message.end()) {
                throw std::runtime_error("Error: 'joint_torques' key not found in message");
                return;
            }

            std::vector<double> joint_torques = it->second.as<std::vector<double>>();

            if (joint_torques.size() != joint_map.size()) {
                throw std::runtime_error("Error: joint_torques size (" + std::to_string(joint_torques.size()) + ") doesn't match number of joints ("
                                         + std::to_string(joint_map.size()) + ")");
            }

            size_t i = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& [joint_value, joint_name] : joint_map) {
                    latestTorques[joint_value] = joint_torques[i++];
                }
            }
        }

        bool receiveMessageSHM() override {
            JointTorques<kBoosterT1JointCount> torques;
            if (!command_reader_.readLatest(&torques, sizeof(torques))) {
                return false;
            }

            std::lock_guard<std::mutex> lock(mutex_);
            size_t i = 0;
            for (const auto& [joint_value, joint_name] : joint_map) {
                latestTorques[joint_value] = torques.torque[i++];
            }
            return true;
        }

        std::map<std::string, msgpack::object> packMessage() override {
            buffer_zone_.clear();
            std::map<std::string, msgpack::object> msg;
            msg["robot_name"] = msgpack::object(name, buffer_zone_);
            msg["pose"] = pose->serialize(buffer_zone_);
            msg["head_pose"] = headPose->serialize(buffer_zone_);
            msg["imu"] = imu->serialize(buffer_zone_);
            msg["joints"] = joints->serialize(buffer_zone_);
            msg["oracle"] = oracle->serialize(buffer_zone_);
            msg["camera_info"] = rgbCameraInfo->serialize(buffer_zone_);

            return msg;
        }

        void sendMessageSHM(bool publishImages) override {
            const BoosterT1SharedState state{pose->toSharedState(),   imu->toSharedState(),      joints->toSharedState<kBoosterT1JointCount>(),
                                             oracle->toSharedState(), headPose->toSharedState(), rgbCameraInfo->toSharedState(),
                                             mujData_->time};
            state_writer_.write(&state, sizeof(state));

            // Camera frames are rendered on the CameraRenderer thread: publish each one once, at the first control
            // step after it was rendered, with the simulation time it shows
            if (publishImages && camera->copyNewFrames(imageBuffer_.data()))
                image_writer_.write(imageBuffer_.data(), imageBuffer_.size());
        }

        std::map<std::string, Sensor*> getSensors() override {
            std::map<std::string, Sensor*> sensors;
            sensors["pose"] = pose;
            sensors["head_pose"] = headPose;
            sensors["imu"] = imu;
            sensors["joints"] = joints;
            sensors["camera"] = camera;
            sensors["camera_info"] = rgbCameraInfo;
            return sensors;
        }

        void applyCommands() override {
            std::lock_guard<std::mutex> lock(mutex_);
            joints->set_torque(latestTorques);
        }

        void update() override {
            pose->update();
            headPose->update();
            imu->update();
            joints->update();
            oracle->update();
            camera->update();
            rgbCameraInfo->update();
        }

        ~BoosterT1() = default;

    private:
        const mjData* mujData_ = nullptr;
        std::map<JointValue, std::string> joint_map;
        std::unordered_map<JointValue, mjtNum> latestTorques;

        std::string shm_dir_;
        SharedMemoryWriter<BoosterT1StateMeta> state_writer_;
        SharedMemoryWriter<BoosterT1ImageMeta> image_writer_;
        std::vector<uint8_t> imageBuffer_;  // persistent rgb+depth concat buffer for image_writer_
        SharedMemoryReader<> command_reader_;
};

}  // namespace spqr
