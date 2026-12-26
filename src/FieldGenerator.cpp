#include "FieldGenerator.h"

#include <unistd.h>

#include <QImage>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <random>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "SceneParser.h"

namespace spqr {

std::string FieldGenerator::generateFieldXML(const FieldConfig& fieldConfig, const std::string& meshDir) {
    pugi::xml_document doc;
    pugi::xml_node mujoco = doc.append_child("mujoco");
    mujoco.append_attribute("model") = "field";

    appendFieldToMuJoCo(mujoco, fieldConfig, meshDir);

    std::ostringstream oss;
    doc.save(oss, "  ");
    return oss.str();
}

void FieldGenerator::appendFieldToMuJoCo(pugi::xml_node& mujocoNode, const FieldConfig& fieldConfig, const std::string& meshDir) {
    // Add assets (textures, materials, goal meshes)
    pugi::xml_node assetNode = mujocoNode.child("asset");
    if (!assetNode) {
        assetNode = mujocoNode.append_child("asset");
    }
    addFieldAssets(assetNode, fieldConfig, meshDir);

    // Add visual settings
    pugi::xml_node visualNode = mujocoNode.child("visual");
    if (!visualNode) {
        visualNode = mujocoNode.append_child("visual");
    }
    pugi::xml_node mapNode = visualNode.child("map");
    if (!mapNode) {
        mapNode = visualNode.append_child("map");
    }
    // The size of the scene is that of the field with its border, not the one MuJoCo computes from
    // its geoms: the depth range scales with it.
    const float extent = std::hypot(fieldConfig.length / 2.0f + kBorder, fieldConfig.width / 2.0f + kBorder);
    pugi::xml_node statisticNode = mujocoNode.append_child("statistic");
    statisticNode.append_attribute("extent") = extent;
    statisticNode.append_attribute("center") = "0 0 0";
    // Near and far planes, as fractions of the extent: 2 cm to 100 m. A closer near plane wastes the
    // precision of the depth buffer (flickering between the grass, its overlay and the lines) and of
    // the depth frames of the robots.
    mapNode.append_attribute("znear") = 0.02f / extent;
    mapNode.append_attribute("zfar") = 100.0f / extent;

    // Add worldbody geometries
    pugi::xml_node worldbodyNode = mujocoNode.child("worldbody");
    if (!worldbodyNode) {
        worldbodyNode = mujocoNode.append_child("worldbody");
    }
    addFieldGeometries(assetNode, worldbodyNode, fieldConfig);

    // Add ball
    std::array<float, 3> ballPosition = {0.0f, 0.0f, 0.4f};  // Center of field, 40cm high
    addBall(assetNode, worldbodyNode, fieldConfig.ball_radius, ballPosition);
}

void FieldGenerator::addFieldAssets(pugi::xml_node& assetNode, const FieldConfig& fieldConfig, const std::string& meshDir) {
    // Grass and paint of the lines: a fine grain (1024 px for 0.75 m, so sharp also from the cameras
    // of the robots), tiled over the field, faint on the grass and fainter on the paint.
    for (auto [name, color, contrast] : {std::tuple{"grass", QColor(58, 128, 60), 0.18f}, std::tuple{"paint", QColor(232, 234, 230), 0.06f}}) {
        pugi::xml_node texture = assetNode.append_child("texture");
        texture.append_attribute("name") = (std::string(name) + "_tex").c_str();
        texture.append_attribute("type") = "2d";
        texture.append_attribute("file") = grainTexture(name, color, contrast).c_str();

        pugi::xml_node material = assetNode.append_child("material");
        material.append_attribute("name") = (std::string(name) + "_mat").c_str();
        material.append_attribute("texture") = (std::string(name) + "_tex").c_str();
        material.append_attribute("texuniform") = "true";
        material.append_attribute("texrepeat") = "1.3333 1.3333";  // repetitions per metre: 0.75 m
        material.append_attribute("specular") = "0.05";
        material.append_attribute("shininess") = "0.05";
        material.append_attribute("reflectance") = "0.0";
    }
}

std::string FieldGenerator::grainTexture(const std::string& name, const QColor& color, float contrast) {
    // Made once, then reused (bump the version when the recipe changes)
    std::ostringstream key;
    key << "v2 " << name << " " << color.name().toStdString() << " " << contrast;
    const std::string path
        = (std::filesystem::temp_directory_path() / ("circus_" + name + "_" + std::to_string(std::hash<std::string>{}(key.str())) + ".png")).string();
    if (std::filesystem::exists(path))
        return path;

    // Value noise in octaves, from 2 px features (strong) to 32 px ones (weak). Every lattice divides
    // the size of the image and wraps around, so the image tiles without seams. Fixed seed: the
    // same image every time.
    constexpr int size = 1024;
    std::vector<float> noise(size * size, 0.0f);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    float amplitude = 1.0f, amplitudes = 0.0f;
    for (int cells = size / 2; cells >= size / 32; cells /= 2, amplitude *= 0.6f) {
        std::vector<float> lattice(cells * cells);
        for (float& value : lattice)
            value = uniform(random);
        const float pixelsPerCell = static_cast<float>(size) / cells;
        for (int y = 0; y < size; ++y) {
            const float fy = y / pixelsPerCell;
            const int y0 = static_cast<int>(fy) % cells, y1 = (y0 + 1) % cells;
            const float ty = fy - std::floor(fy), sy = ty * ty * (3.0f - 2.0f * ty);  // smoothstep
            for (int x = 0; x < size; ++x) {
                const float fx = x / pixelsPerCell;
                const int x0 = static_cast<int>(fx) % cells, x1 = (x0 + 1) % cells;
                const float tx = fx - std::floor(fx), sx = tx * tx * (3.0f - 2.0f * tx);
                const float top = lattice[y0 * cells + x0] + sx * (lattice[y0 * cells + x1] - lattice[y0 * cells + x0]);
                const float bottom = lattice[y1 * cells + x0] + sx * (lattice[y1 * cells + x1] - lattice[y1 * cells + x0]);
                noise[y * size + x] += amplitude * (top + sy * (bottom - top));
            }
        }
        amplitudes += amplitude;
    }

    // The mean is the given color, the noise (in [-1, 1]) scaled by contrast varies its brightness
    QImage image(size, size, QImage::Format_RGB32);
    for (int y = 0; y < size; ++y) {
        QRgb* out = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < size; ++x) {
            const float factor = 1.0f + contrast * noise[y * size + x] / amplitudes;
            auto channel = [factor](int value) { return std::clamp(static_cast<int>(value * factor + 0.5f), 0, 255); };
            out[x] = qRgb(channel(color.red()), channel(color.green()), channel(color.blue()));
        }
    }

    // Written aside and renamed, so that another circus never reads half an image
    const std::string partial = path + "." + std::to_string(getpid());
    if (!image.save(QString::fromStdString(partial), "PNG"))
        throw std::runtime_error("Cannot write the texture " + partial);
    std::filesystem::rename(partial, path);
    return path;
}

void FieldGenerator::addFieldGeometries(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, const FieldConfig& fieldConfig) {
    // The field with its border
    pugi::xml_node ground = worldbodyNode.append_child("geom");
    ground.append_attribute("name") = "ground_plane";
    ground.append_attribute("type") = "plane";
    std::ostringstream size;
    size << (fieldConfig.length / 2.0f + kBorder) << " " << (fieldConfig.width / 2.0f + kBorder) << " 0.1";
    ground.append_attribute("size") = size.str().c_str();
    ground.append_attribute("pos") = "0 0 0.001";
    ground.append_attribute("material") = "grass_mat";
    ground.append_attribute("condim") = "3";
    // No rolling friction: MuJoCo takes the larger of the two geoms', and the ball sets its own (see addBall).
    // The robots' geoms have a higher priority, so their contacts use only their own values.
    ground.append_attribute("friction") = "0.01 0.01 0";

    addLines(worldbodyNode, fieldConfig);

    addGoal(assetNode, worldbodyNode, fieldConfig, "left_goal", -1.0f);
    addGoal(assetNode, worldbodyNode, fieldConfig, "right_goal", 1.0f);
}

void FieldGenerator::addLines(pugi::xml_node& worldbodyNode, const FieldConfig& field) {
    // Straight pieces of paint, as (x1, y1, x2, y2) of their centre line. The outer edges of the
    // touch and goal lines are at the declared size of the field; every piece is longer by half
    // the line width at both ends, so that the corners are closed.
    const float line = field.line_width;
    const float halfLength = field.length / 2.0f - line / 2.0f;
    const float halfWidth = field.width / 2.0f - line / 2.0f;
    std::vector<std::array<float, 4>> pieces = {
        {-halfLength, halfWidth, halfLength, halfWidth},
        {-halfLength, -halfWidth, halfLength, -halfWidth},
        {-halfLength, -halfWidth, -halfLength, halfWidth},
        {halfLength, -halfWidth, halfLength, halfWidth},
        {0.0f, -halfWidth, 0.0f, halfWidth},
    };
    for (float side : {-1.0f, 1.0f}) {
        // Goal and penalty areas, open on the goal line
        for (auto [depth, span] :
             {std::pair{field.goal_area_length, field.goal_area_width}, std::pair{field.penalty_area_length, field.penalty_area_width}}) {
            const float goalLine = side * halfLength, inner = side * (halfLength - depth);
            pieces.push_back({goalLine, span / 2.0f, inner, span / 2.0f});
            pieces.push_back({goalLine, -span / 2.0f, inner, -span / 2.0f});
            pieces.push_back({inner, -span / 2.0f, inner, span / 2.0f});
        }
        // Penalty mark: a cross three line widths long (pieces are extended by the half widths)
        const float mark = side * (field.length / 2.0f - field.penalty_mark_distance);
        pieces.push_back({mark - line, 0.0f, mark + line, 0.0f});
        pieces.push_back({mark, -line, mark, line});
    }
    pieces.push_back({-line, 0.0f, line, 0.0f});  // centre mark, across the halfway line
    // Centre circle: short chords, at most 3 mm off the circle; each is a draw call of every robot camera
    const int chords = 64;
    for (int i = 0; i < chords; ++i) {
        const float a1 = 2.0f * static_cast<float>(M_PI) * i / chords, a2 = 2.0f * static_cast<float>(M_PI) * (i + 1) / chords;
        pieces.push_back({field.center_radius * std::cos(a1), field.center_radius * std::sin(a1), field.center_radius * std::cos(a2),
                          field.center_radius * std::sin(a2)});
    }

    // Flat rectangles (finite planes) 2 mm above the grass, enough for the depth buffer to tell them
    // apart: no sides to see. Visual only, the ball rolls on the ground plane.
    constexpr float lift = 0.002f;
    for (size_t i = 0; i < pieces.size(); ++i) {
        const auto [x1, y1, x2, y2] = pieces[i];
        const bool chord = i >= pieces.size() - chords;
        // Chords are lengthened just enough to overlap, the other pieces by half the line width
        const float halfPiece = std::hypot(x2 - x1, y2 - y1) / 2.0f + (chord ? 0.003f : line / 2.0f);
        pugi::xml_node geom = worldbodyNode.append_child("geom");
        geom.append_attribute("name") = ("field_line_" + std::to_string(i)).c_str();
        geom.append_attribute("type") = "plane";
        std::ostringstream pos, halfSize, euler;
        pos << (x1 + x2) / 2.0f << " " << (y1 + y2) / 2.0f << " " << 0.001f + lift;
        halfSize << halfPiece << " " << line / 2.0f << " " << line;  // the third is the spacing of the rendering grid
        euler << "0 0 " << std::atan2(y2 - y1, x2 - x1);
        geom.append_attribute("pos") = pos.str().c_str();
        geom.append_attribute("size") = halfSize.str().c_str();
        geom.append_attribute("euler") = euler.str().c_str();
        geom.append_attribute("material") = "paint_mat";
        geom.append_attribute("contype") = "0";
        geom.append_attribute("conaffinity") = "0";
    }
}

void FieldGenerator::addGoal(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, const FieldConfig& field, const std::string& name,
                             float side) {
    // The goal is the free space between the posts (goalWidth), under the crossbar (goalHeight) and
    // behind the goal line (goalDepth). Posts and crossbar are as thick as the lines and stand on the
    // goal line; a thinner frame holds the net.
    const float post = field.line_width / 2.0f;                      // radius of posts and crossbar
    const float frame = post / 2.0f;                                 // radius of the frame of the net
    constexpr float strand = 0.003f;                                 // radius of the strands of the net
    constexpr float mesh = 0.10f;                                    // spacing of the strands
    const float goalLine = side * (field.length / 2.0f - post);      // axis of the posts
    const float back = goalLine + side * (post + field.goal_depth);  // the net at the back
    const float postY = field.goal_width / 2.0f + post;              // axis of the posts
    const float barZ = field.goal_height + post;                     // axis of the crossbar
    const float bottom = goalLine + side * post;                     // where the net starts, behind the posts

    // The strands of the net, all along an axis: boxes of one mesh, since each geom is a draw call of every robot camera
    std::ostringstream vertices, faces;
    int corners = 0;
    auto addStrand = [&](float x1, float y1, float z1, float x2, float y2, float z2) {
        for (int c = 0; c < 8; ++c)
            vertices << (c & 1 ? std::max(x1, x2) + strand : std::min(x1, x2) - strand) << " "
                     << (c & 2 ? std::max(y1, y2) + strand : std::min(y1, y2) - strand) << " "
                     << (c & 4 ? std::max(z1, z2) + strand : std::min(z1, z2) - strand) << " ";
        // Two triangles a side
        for (int c : {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5})
            faces << corners + c << " ";
        corners += 8;
    };

    int count = 0;
    // A cylinder between two points. Numbered unless named.
    auto tube = [&](float x1, float y1, float z1, float x2, float y2, float z2, float radius, const char* rgba, const std::string& suffix = "") {
        pugi::xml_node geom = worldbodyNode.append_child("geom");
        geom.append_attribute("name") = (name + "_" + (suffix.empty() ? std::to_string(count++) : suffix)).c_str();
        geom.append_attribute("type") = "cylinder";
        std::ostringstream fromTo;
        fromTo << x1 << " " << y1 << " " << z1 << " " << x2 << " " << y2 << " " << z2;
        geom.append_attribute("fromto") = fromTo.str().c_str();
        geom.append_attribute("size") = radius;
        geom.append_attribute("rgba") = rgba;
    };

    // Posts (up to the top of the crossbar) and crossbar
    constexpr const char* white = "0.92 0.92 0.92 1";
    // The posts are named as the Oracle looks for them: left is +y
    for (float y : {-postY, postY})
        tube(goalLine, y, 0.0f, goalLine, y, barZ + post, post, white, y > 0.0f ? "left_post" : "right_post");
    tube(goalLine, -postY, barZ, goalLine, postY, barZ, post, white);

    // Frame: back posts, bars on the ground and at the height of the crossbar
    constexpr const char* gray = "0.75 0.75 0.75 1";
    for (float y : {-postY, postY}) {
        tube(back, y, 0.0f, back, y, barZ, frame, gray);
        tube(bottom, y, frame, back, y, frame, frame, gray);
        tube(goalLine, y, barZ, back, y, barZ, frame, gray);
    }
    tube(back, -postY, frame, back, postY, frame, frame, gray);
    tube(back, -postY, barZ, back, postY, barZ, frame, gray);

    // Net: strands every 10 cm at the back, on the sides and on top
    const float depth = std::abs(back - bottom);
    for (float z = mesh; z < barZ; z += mesh) {
        addStrand(back, -postY, z, back, postY, z);
        for (float y : {-postY, postY})
            addStrand(bottom, y, z, back, y, z);
    }
    for (float y = -postY + mesh; y < postY; y += mesh) {
        addStrand(back, y, 0.0f, back, y, barZ);
        addStrand(goalLine, y, barZ, back, y, barZ);
    }
    for (float d = mesh; d < depth; d += mesh) {
        const float x = bottom + side * d;
        for (float y : {-postY, postY})
            addStrand(x, y, 0.0f, x, y, barZ);
        addStrand(x, -postY, barZ, x, postY, barZ);
    }
    pugi::xml_node netMesh = assetNode.append_child("mesh");
    netMesh.append_attribute("name") = (name + "_net").c_str();
    netMesh.append_attribute("vertex") = vertices.str().c_str();
    netMesh.append_attribute("face") = faces.str().c_str();
    pugi::xml_node netGeom = worldbodyNode.append_child("geom");
    netGeom.append_attribute("name") = (name + "_net").c_str();
    netGeom.append_attribute("type") = "mesh";
    netGeom.append_attribute("mesh") = (name + "_net").c_str();
    netGeom.append_attribute("rgba") = "0.85 0.85 0.85 1";
    netGeom.append_attribute("contype") = "0";
    netGeom.append_attribute("conaffinity") = "0";

    // The strands do not collide: the net stops the ball (and the robots) with thin invisible
    // panels at the back, on the sides and on top (group 3, hidden).
    constexpr float halfThickness = 0.01f;
    const float middle = (bottom + back) / 2.0f;
    struct Panel {
            const char* name;
            float x, y, z, halfX, halfY, halfZ;
    };
    for (const Panel& panel : {Panel{"back", back, 0.0f, barZ / 2.0f, halfThickness, postY, barZ / 2.0f},
                               Panel{"left", middle, postY, barZ / 2.0f, depth / 2.0f, halfThickness, barZ / 2.0f},
                               Panel{"right", middle, -postY, barZ / 2.0f, depth / 2.0f, halfThickness, barZ / 2.0f},
                               Panel{"top", middle, 0.0f, barZ, depth / 2.0f, postY, halfThickness}}) {
        pugi::xml_node geom = worldbodyNode.append_child("geom");
        geom.append_attribute("name") = (name + "_net_" + panel.name).c_str();
        geom.append_attribute("type") = "box";
        std::ostringstream pos, halfSize;
        pos << panel.x << " " << panel.y << " " << panel.z;
        halfSize << panel.halfX << " " << panel.halfY << " " << panel.halfZ;
        geom.append_attribute("pos") = pos.str().c_str();
        geom.append_attribute("size") = halfSize.str().c_str();
        geom.append_attribute("group") = "3";
    }
}

void FieldGenerator::addBall(pugi::xml_node& assetNode, pugi::xml_node& worldbodyNode, float ballRadius,
                             const std::array<float, 3>& initialPosition) {
    // Add ball texture
    pugi::xml_node ballTexture = assetNode.append_child("texture");
    ballTexture.append_attribute("name") = "ball_diffuse";
    std::string ballTexturePath = std::string(PROJECT_ROOT) + "/resources/textures/ball.png";
    ballTexture.append_attribute("file") = ballTexturePath.c_str();
    ballTexture.append_attribute("type") = "2d";

    pugi::xml_node ballMat = assetNode.append_child("material");
    ballMat.append_attribute("name") = "ball_mat";
    ballMat.append_attribute("texture") = "ball_diffuse";
    ballMat.append_attribute("texrepeat") = "1 1";
    ballMat.append_attribute("specular") = "0.3";
    ballMat.append_attribute("shininess") = "0.5";
    ballMat.append_attribute("reflectance") = "0.05";
    // White, so that the texture keeps its own colors (rgba multiplies it).
    ballMat.append_attribute("rgba") = "1 1 1 1";

    // The mesh, modelled with a mean radius of kMeshRadius, scaled to the ball's
    constexpr float kMeshRadius = 0.1123f;
    pugi::xml_node ballMesh = assetNode.append_child("mesh");
    ballMesh.append_attribute("name") = "ball_mesh";
    std::string ballMeshPath = std::string(PROJECT_ROOT) + "/resources/meshes/ball/ball.obj";
    ballMesh.append_attribute("file") = ballMeshPath.c_str();
    const std::string meshScale = std::to_string(ballRadius / kMeshRadius);
    ballMesh.append_attribute("scale") = (meshScale + " " + meshScale + " " + meshScale).c_str();

    // Add ball body
    pugi::xml_node ballBody = worldbodyNode.append_child("body");
    ballBody.append_attribute("name") = "ball";
    std::ostringstream ballPosStream;
    ballPosStream << initialPosition[0] << " " << initialPosition[1] << " " << initialPosition[2];
    ballBody.append_attribute("pos") = ballPosStream.str().c_str();

    // Add freejoint for unconstrained movement
    ballBody.append_child("freejoint");

    // Calculate ball properties
    // Size 5 ball: mass = 425g, radius from config (typically 0.11m for 22cm diameter)
    float mass = 0.425f;  // kg
    // Inertia for thin spherical shell: (2/3)*m*r^2
    float inertia = (2.0f / 3.0f) * mass * ballRadius * ballRadius;

    // Add inertial properties
    pugi::xml_node inertial = ballBody.append_child("inertial");
    inertial.append_attribute("mass") = "0.425";
    std::ostringstream inertiaStream;
    inertiaStream << inertia << " " << inertia << " " << inertia;
    inertial.append_attribute("diaginertia") = inertiaStream.str().c_str();
    inertial.append_attribute("pos") = "0 0 0";

    // It collides as a true sphere of the configured radius, round and cheap; the textured mesh is only
    // drawn (the sphere is in group 3, hidden like the robots' collision geoms)
    pugi::xml_node ballGeom = ballBody.append_child("geom");
    ballGeom.append_attribute("name") = "ball_geom";
    ballGeom.append_attribute("type") = "sphere";
    ballGeom.append_attribute("size") = std::to_string(ballRadius).c_str();
    ballGeom.append_attribute("group") = "3";
    ballGeom.append_attribute("condim") = "6";
    // It meets the ground, the goals and other robots' shapes (contype 1) and the T2's meshes (2), not its soles (4)
    ballGeom.append_attribute("contype") = "0";
    ballGeom.append_attribute("conaffinity") = "3";
    // A football's bounce as colosseum's (the middles of its randomized ranges); the ball's count in every contact
    ballGeom.append_attribute("solref") = "-40000 -70";
    ballGeom.append_attribute("solimp") = "0.5 0.6 0.001 0.5 2";
    ballGeom.append_attribute("priority") = "2";
    // Rolling friction so that the ball slows down like the real one, kRollingDecel: a shell rolling on a plane
    // slows down by 3 * mu * g / (5 * r)
    const float rolling = 5.f * ballRadius * kRollingDecel / (3.f * 9.81f);
    ballGeom.append_attribute("friction") = ("0.8 0.005 " + std::to_string(rolling)).c_str();  // sliding, torsional, rolling

    pugi::xml_node ballVisual = ballBody.append_child("geom");
    ballVisual.append_attribute("name") = "ball_visual";
    ballVisual.append_attribute("type") = "mesh";
    ballVisual.append_attribute("mesh") = "ball_mesh";
    ballVisual.append_attribute("material") = "ball_mat";
    ballVisual.append_attribute("contype") = "0";
    ballVisual.append_attribute("conaffinity") = "0";
    ballVisual.append_attribute("density") = "0";
}

}  // namespace spqr
