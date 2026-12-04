#pragma once

#include <mujoco/mujoco.h>

#include <Eigen/Eigen>
#include <cmath>

#include "sensors/Pose.h"
#include "sensors/Sensor.h"

namespace spqr {

struct GroundRelativePositionData {
        double position[3] = {};
        double quatOrientation[4] = {1.0, 0.0, 0.0, 0.0};  // w, x, y, z
};

// Pose of a body or site relative to the ground projection of a reference Pose.
// Reference frame: (trunk_x, trunk_y, 0) with yaw-only rotation of the trunk.
// The orientation is that of the target's own frame.
class GroundRelativePosition : public Sensor {
    public:
        enum class TargetType { Body, Site };

        GroundRelativePosition(mjModel* mujModel, mjData* mujData, const char* name, TargetType type, Pose* referencePose)
            : mujData_(mujData), type_(type), referencePose_(referencePose) {
            if (type_ == TargetType::Site)
                targetId_ = mj_name2id(mujModel, mjOBJ_SITE, name);
            else
                targetId_ = mj_name2id(mujModel, mjOBJ_BODY, name);
        }

        void doUpdate() override {
            const bool site = type_ == TargetType::Site;
            const Eigen::Vector3d targetPos(site ? &mujData_->site_xpos[3 * targetId_] : &mujData_->xpos[3 * targetId_]);
            // MuJoCo matrices are row-major
            const Eigen::Matrix3d targetRot = Eigen::Map<const Eigen::Matrix<double, 3, 3, Eigen::RowMajor>>(
                site ? &mujData_->site_xmat[9 * targetId_] : &mujData_->xmat[9 * targetId_]);

            Eigen::Vector4d refQuatVec = referencePose_->getQuatOrientation();
            Eigen::Quaterniond refQuat(refQuatVec(0), refQuatVec(1), refQuatVec(2), refQuatVec(3));
            Eigen::Vector3d refPos = referencePose_->getPosition();

            double w = refQuat.w(), x = refQuat.x(), y = refQuat.y(), z = refQuat.z();
            double yaw = std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z));
            Eigen::Quaterniond groundQuat(Eigen::AngleAxisd(yaw, Eigen::Vector3d::UnitZ()));
            Eigen::Vector3d groundPos(refPos.x(), refPos.y(), 0.0);

            position_ = groundQuat.conjugate() * (targetPos - groundPos);
            orientation_ = (groundQuat.conjugate() * Eigen::Quaterniond(targetRot)).normalized();
        }

        msgpack::object doSerialize(msgpack::zone& z) override {
            std::vector<double> position_vec = {position_(0), position_(1), position_(2)};
            std::map<std::string, msgpack::object> data;
            data["position"] = msgpack::object(position_vec, z);
            std::vector<double> quat_vec = {orientation_.w(), orientation_.x(), orientation_.y(), orientation_.z()};
            data["quat_orientation"] = msgpack::object(quat_vec, z);
            return msgpack::object(data, z);
        }

        GroundRelativePositionData toSharedState() const {
            GroundRelativePositionData data;
            for (int i = 0; i < 3; ++i) {
                data.position[i] = position_(i);
            }
            data.quatOrientation[0] = orientation_.w();
            data.quatOrientation[1] = orientation_.x();
            data.quatOrientation[2] = orientation_.y();
            data.quatOrientation[3] = orientation_.z();
            return data;
        }

        Eigen::Vector3d getPosition() const {
            return position_;
        }

    private:
        mjData* mujData_;
        int targetId_;
        TargetType type_;
        Pose* referencePose_;

        Eigen::Vector3d position_;
        Eigen::Quaterniond orientation_ = Eigen::Quaterniond::Identity();
};

}  // namespace spqr
