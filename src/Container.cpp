#include "Container.h"

#include <yaml-cpp/node/node.h>
#include <yaml-cpp/yaml.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>

#include "CircusNetwork.h"
#include "Constants.h"
#include "robots/Robot.h"

// for the forward declarations
#include "Team.h"
#include "robots/Robot.h"

namespace spqr {

Container::Container(const std::string& name, const std::string& sockPath) : name(name), curlClient(sockPath), state(ContainerState::NONE) {}

Container::~Container() {
    switch (state) {
        case ContainerState::RUNNING:
            stop();
            remove();
            break;
        case ContainerState::IDLE:
            remove();
            break;
        case ContainerState::REMOVED:
            break;
        case ContainerState::NONE:
            break;
    }
}

void Container::checkDockerApi() {
    std::string req_res = curlClient.request(GET, "/version", 200);
    const std::string v = nlohmann::json::parse(req_res)["ApiVersion"];
    int major = 0, minor = 0;
    std::sscanf(v.c_str(), "%d.%d", &major, &minor);
    // Docker 28.2 introduced DiscoveredDevices in the return payload of /info. We need it to check whether the host has a gpu.
    if (major == 1 && minor < 50)
        throw std::runtime_error("Docker API " + v + " is too old: circus needs Docker >= 28.2 (API 1.50)");
}

bool Container::hasNvidiaGPU() {
    checkDockerApi();

    std::string req_res = curlClient.request(GET, "/info", 200);
    const nlohmann::json info = nlohmann::json::parse(req_res);
    for (const nlohmann::json& dev : info.value("DiscoveredDevices", nlohmann::json::array()))
        if (dev.value("ID", "").starts_with("nvidia.com/gpu"))
            return true;
    return false;
}

void Container::create(const std::shared_ptr<Robot>& robot, const std::string& image, const std::vector<std::string>& binds,
                       const std::string& connectMode) {
    auto envOrDefault = [](const char* key, const char* fallback) -> std::string {
        const char* value = std::getenv(key);
        return (value && *value) ? std::string(value) : std::string(fallback);
    };

    nlohmann::json payload;
    payload["Image"] = image;

    std::vector<std::string> binds_with_x11 = binds;
    binds_with_x11.push_back("/tmp/.X11-unix:/tmp/.X11-unix:rw");

    std::string xauth_path = envOrDefault("XAUTHORITY", "/root/.Xauthority");
    binds_with_x11.push_back(xauth_path + ":/root/.Xauthority:rw");

    payload["HostConfig"]
        = {{"Binds", binds_with_x11},
           {"CapAdd", {"SYS_NICE", "IPC_LOCK"}},
           {"SecurityOpt", {"seccomp=unconfined"}},
           {"Ulimits", nlohmann::json::array({{{"Name", "memlock"}, {"Soft", -1}, {"Hard", -1}}, {{"Name", "rtprio"}, {"Soft", 99}, {"Hard", 99}}})},
           {"Privileged", true},
           // Room in /dev/shm (64 MB by default) for the frameworks that pass camera frames through shared memory
           {"ShmSize", 2LL << 30},
           {"NetworkMode", CIRCUS_NETWORK_NAME}};

    if (hasNvidiaGPU()) {
        payload["HostConfig"]["DeviceRequests"] = nlohmann::json::array();
        payload["HostConfig"]["DeviceRequests"].push_back({
            {"Driver", "nvidia"},
            {"Count", -1},
            {"Capabilities", nlohmann::json::array({nlohmann::json::array({"gpu"})})},
        });
    }

    payload["NetworkingConfig"]
        = {{"EndpointsConfig",
            {{CIRCUS_NETWORK_NAME,
              {{"IPAMConfig", {{"IPv4Address", UAN_SEVEN_CIU + std::to_string(robot->team->number) + "." + std::to_string(robot->number + 10)}}}}}}}};

    payload["Env"] = {"ROBOT_NAME=" + robot->name,
                      "SERVER_IP=" CIRCUS_NETWORK_GATEWAY,
                      "CIRCUS_PORT=" + std::to_string(frameworkCommunicationPort),
                      "TEAM_NUMBER=" + std::to_string(robot->team->number),
                      "PLAYER_NUMBER=" + std::to_string(robot->number),
                      "PLAYER_ROLE=" + robot->role,
                      "TEAM_COLOR=" + robot->colorName,
                      "CIRCUS_SIMULATION=1",
                      "DISPLAY=" + envOrDefault("DISPLAY", ":0"),
                      "QT_X11_NO_MITSHM=1",
                      "NVIDIA_VISIBLE_DEVICES=all",
                      "NVIDIA_DRIVER_CAPABILITIES=all",
                      "XAUTHORITY=/root/.Xauthority",
                      "XDG_RUNTIME_DIR=/run/user/0",
                      "ROBOT_STACK=booster",
                      "CIRCUS_SHM_DIR=" + std::string(sharedMemoryPath),
                      "CONNECT_MODE=" + connectMode,  // SHM: questo serve per simbridge, per sapere che modalità attivare
                      "JOYSTICK_DEVICE=" + envOrDefault("JOYSTICK_DEVICE", "/dev/input/js0"),
                      "TASK_NAME=" + envOrDefault("TASK_NAME", "t1-velocity"),
                      "BACKEND=" + envOrDefault("BACKEND", "booster")};

    // Model simulated by booster-motion (T1 | K1 | T2), derived from the scene robot type (e.g. "Booster-T2" -> "T2")
    std::string robotModel = robot->type;
    if (robotModel.starts_with("Booster-"))
        robotModel = robotModel.substr(std::string("Booster-").size());
    payload["Env"].push_back("ROBOT_MODEL=" + robotModel);

    payload["Env"].push_back("SPAWN_X=" + std::to_string(robot->initPosition.x()));
    payload["Env"].push_back("SPAWN_Y=" + std::to_string(robot->initPosition.y()));
    payload["Env"].push_back("SPAWN_THETA=" + std::to_string(robot->initOrientation.z()));

    payload["Tty"] = true;
    payload["OpenStdin"] = true;

    curlClient.request(DELETE, remove_container_endpoint(name) + "?force=true", 0);

    std::string endpoint = create_container_endpoint(name);
    std::string resp_raw = curlClient.request(POST, endpoint, CREATE_OK_RESPONSE, &payload);

    nlohmann::json resp = nlohmann::json::parse(resp_raw);
    if (!resp.contains("Id"))
        throw std::runtime_error("Docker create failed");

    id = resp["Id"];
    state = ContainerState::IDLE;
}

void Container::start() {
    if (state != ContainerState::IDLE)
        throw std::runtime_error("Failed to start container " + name + " which is not IDLE.");

    const std::string endpoint = start_container_endpoint(id);
    curlClient.request(POST, endpoint, START_OK_RESPONSE);
    state = ContainerState::RUNNING;
}

void Container::stop() {
    if (state != ContainerState::RUNNING)
        throw std::runtime_error("Failed to stop container " + name + " which is not RUNNING.");

    const std::string endpoint = stop_container_endpoint(id);
    curlClient.request(POST, endpoint, 0);
    state = ContainerState::IDLE;
}

void Container::remove() {
    if (state != ContainerState::IDLE)
        throw std::runtime_error("Failed to remove container " + name + " which is not IDLE.");

    const std::string endpoint = remove_container_endpoint(id);
    curlClient.request(DELETE, endpoint, DELETE_OK_RESPONSE);
    state = ContainerState::REMOVED;
}

}  // namespace spqr
