#pragma once

#include <QColor>
#include <array>
#include <pugixml.hpp>
#include <string>

namespace spqr {

struct FieldConfig;

class FieldGenerator {
    public:
        /**
         * Generate MuJoCo XML for a field based on field configuration
         * @param fieldConfig Field dimensions and specifications
         * @param meshDir Base directory (unused, kept for API compatibility)
         * @return XML string containing the complete field definition
         */
        static std::string generateFieldXML(const FieldConfig& fieldConfig, const std::string& meshDir);

        /**
         * Generate field XML and append it to an existing mujoco node
         * @param mujocoNode Parent mujoco XML node
         * @param fieldConfig Field dimensions and specifications
         * @param meshDir Base directory (unused, kept for API compatibility)
         */
        static void appendFieldToMuJoCo(pugi::xml_node& mujocoNode, const FieldConfig& fieldConfig, const std::string& meshDir);

    private:
        static constexpr float kBorder = 1.0f;  // [m] grass around the lines: the scene ends there
        // [m/s^2] rolling deceleration of the real ball, measured by the team (frictionDecel in maximus' ball_model.yaml)
        static constexpr float kRollingDecel = 0.26f;

        /**
         * Add field assets (grass and paint materials) to the asset node
         */
        static void addFieldAssets(pugi::xml_node& assetNode, const FieldConfig& fieldConfig, const std::string& meshDir);

        /**
         * Generates a tileable image of fine grain (fractal value noise) around a color and saves it
         * as a PNG in the temporary directory, unless an image with the same recipe is already there.
         * @param name Name of the image (e.g. "grass")
         * @param color Mean color of the image
         * @param contrast Largest change of brightness given by the grain (0.1 = 10%)
         * @return Path of the image
         * @throws std::runtime_error if the image cannot be written
         */
        static std::string grainTexture(const std::string& name, const QColor& color, float contrast);

        /**
         * Add the lines and marks of the field as flat rectangles with the paint material
         */
        static void addLines(pugi::xml_node& worldbodyNode, const FieldConfig& field);

        /**
         * Add field geometries (ground, lines, goals) to the worldbody node, and the meshes of the nets to the asset node
         */
        static void addFieldGeometries(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, const FieldConfig& fieldConfig);

        /**
         * Add a goal behind a goal line: posts and crossbar (colliding), the frame of the net
         * (colliding), the net (drawn only) and invisible panels that make the net stop the ball.
         * goalWidth, goalHeight and goalDepth of the field are the free space inside the goal.
         * @param assetNode Parent asset node for the mesh of the net
         * @param worldbodyNode Parent worldbody node
         * @param field Field configuration with goal dimensions
         * @param name Name prefix for the goal geoms (e.g. "left_goal")
         * @param side -1 for the goal at negative x, 1 for the one at positive x
         */
        static void addGoal(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, const FieldConfig& field, const std::string& name, float side);

        /**
         * Add ball to the scene
         * @param assetNode Parent asset node for ball materials
         * @param worldbodyNode Parent worldbody node
         * @param ballRadius Ball radius from field config
         * @param initialPosition Initial ball position (x, y, z)
         */
        static void addBall(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, float ballRadius, const std::array<float, 3>& initialPosition);
};

}  // namespace spqr
