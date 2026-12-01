#pragma once

#include <map>
#include <string>

#include "MujocoContext.h"

namespace spqr {

struct SceneSpec;

// Text commands of the sidebar console. Simulator commands (mvr, mvb, shootb) act on MuJoCo
// directly; referee commands are translated into actions of the official GameController.
// The commands depend on the scene: mvr is always available (bounded by the field in soccer
// scenes), mvb and shootb need the ball of a soccer scene, referee commands need a game.
class CommandConsole {
    public:
        static CommandConsole& instance() {
            static CommandConsole console;
            return console;
        }

        void configure(const SceneSpec& scene, bool game);
        void bindMujoco(MujocoContext* mujContext);

        std::map<std::string, std::string> availableCommands() const;
        bool isCommandValid(const std::string& command) const;
        std::string handleCommand(std::string command);

    private:
        CommandConsole() = default;
        CommandConsole(const CommandConsole&) = delete;
        CommandConsole& operator=(const CommandConsole&) = delete;

        bool checkFieldBounds(double x, double y) const;
        std::string handleMoveRobot(const std::string& team, int robotId, double x, double y, double theta);
        std::string handleMoveBall(double x, double y);
        std::string handleShootBall(double x, double y, double speed, double direction);
        std::string handleReferee(const std::string& command);

        MujocoContext* mujContext_ = nullptr;
        bool soccer_ = false;  // the scene has a field and a ball
        bool game_ = false;    // the official GameController runs
        double fieldWidth_ = 0.0;
        double fieldHeight_ = 0.0;
};

}  // namespace spqr
