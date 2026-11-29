#include "../src/ffvr_hands_math.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace ffvr::hands;
namespace {
unsigned checks = 0;
void Check(bool value, const char *text) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", text);
        std::exit(1);
    }
}
bool Near(float a, float b) { return std::fabs(a - b) < .0001f; }
Controller Hand(float x) {
    Controller hand;
    hand.gripValid = hand.aimValid = true;
    hand.grip.position = {x, -.15f, -.55f};
    hand.aim = hand.grip;
    hand.sampleTick = 100;
    return hand;
}
} // namespace
int main() {
    Eye eye;
    Vertex v{};
    Check(Project({0, 0, -1}, eye, {}, v) && Near(v.x, 0) && Near(v.y, 0) && Near(v.w, 1),
          "RH -Z forward projects to center");
    Project({0, 0, -.025f}, eye, {}, v);
    Check(Near(v.z, 0), "D3D near depth is zero");
    Project({0, 0, -20}, eye, {}, v);
    Check(Near(v.z / v.w, 1), "D3D far depth is one");
    Project({0, 0, 1}, eye, {}, v);
    Check(v.w < 0, "behind-eye points preserve homogeneous clipping");
    eye.angleLeft = -.9f;
    eye.angleRight = .6f;
    eye.angleDown = -.7f;
    eye.angleUp = .85f;
    Project({std::tan(eye.angleLeft), 0, -1}, eye, {}, v);
    Check(Near(v.x / v.w, -1), "asymmetric left frustum edge");
    Project({std::tan(eye.angleRight), 0, -1}, eye, {}, v);
    Check(Near(v.x / v.w, 1), "asymmetric right frustum edge");
    Project({0, std::tan(eye.angleDown), -1}, eye, {}, v);
    Check(Near(v.y / v.w, -1), "asymmetric bottom edge");
    Project({0, std::tan(eye.angleUp), -1}, eye, {}, v);
    Check(Near(v.y / v.w, 1), "asymmetric top edge");
    Eye left = eye, right = eye;
    left.pose.position.x = -.032f;
    right.pose.position.x = .032f;
    Vertex l{}, r{};
    Project({0, 0, -.5f}, left, {}, l);
    Project({0, 0, -.5f}, right, {}, r);
    Check(l.x / l.w > r.x / r.w, "near hand has correct binocular parallax");
    const float angle = .6f;
    const Quat rotation{0, std::sin(angle * .5f), 0, std::cos(angle * .5f)};
    Eye rotated = eye;
    rotated.pose.position = {2, 1, -3};
    rotated.pose.orientation = rotation;
    const Vec3 point{.1f, .2f, -.6f};
    Project(point, eye, {}, l);
    Project(Add(rotated.pose.position, Rotate(rotation, point)), rotated, {}, r);
    Check(Near(l.x, r.x) && Near(l.y, r.y) && Near(l.z, r.z) && Near(l.w, r.w),
          "view inverse cancels a common world transform");
    std::array<Controller, 2> hands{Hand(-.2f), Hand(.2f)};
    const auto mesh = BuildMesh(eye, hands, 120, true);
    Check(mesh.size() > 1000 && mesh.size() < 4096 && mesh.size() % 3 == 0,
          "bounded procedural triangle mesh");
    bool blue = false, orange = false, finite = true;
    for (const auto &vertex : mesh) {
        blue |= vertex.b > vertex.r * 1.5f;
        orange |= vertex.r > vertex.b * 1.5f;
        finite &= std::isfinite(vertex.x) && std::isfinite(vertex.y) && std::isfinite(vertex.z) &&
                  std::isfinite(vertex.w);
    }
    Check(blue && orange && finite, "left/right colors and finite geometry");
    Check(BuildMesh(eye, hands, 120, false).empty(), "unfocused hands hidden");
    Check(BuildMesh(eye, hands, 251, true).empty(), "stale pose hidden rather than frozen");
    hands[0].gripValid = hands[0].aimValid = false;
    const auto one = BuildMesh(eye, hands, 120, true);
    Check(!one.empty() && one.size() < mesh.size(), "one lost hand does not hide the other");
    hands[1].gripValid = false;
    Check(!BuildMesh(eye, hands, 120, true).empty(), "independent valid aim can show ray");
    hands[1].aimValid = false;
    Check(BuildMesh(eye, hands, 120, true).empty(), "invalid grip and aim hide everything");
    hands = {Hand(-.2f), Hand(.2f)};
    hands[0].grip.orientation = {0, 0, 0, 0};
    hands[0].aimValid = false;
    Check(BuildMesh(eye, hands, 120, true).size() == one.size(),
          "invalid quaternion rejected without corrupting other hand");
    hands = {Hand(-.2f), Hand(.2f)};
    hands[0].grip.position.x = 20;
    hands[0].aim.position.x = 20;
    Check(BuildMesh(eye, hands, 120, true).size() == one.size(), "out-of-reach pose rejected");
    hands = {Hand(-.2f), Hand(.2f)};
    hands[0].sampleTick = hands[1].sampleTick = 0xfffffff0u;
    Check(!BuildMesh(eye, hands, 0x30u, true).empty(), "pose age handles tick wrap");
    hands = {Hand(-.2f), Hand(.2f)};
    hands[0].trigger = hands[0].squeeze = 1;
    const auto curled = BuildMesh(eye, hands, 120, true);
    bool moved = false;
    for (std::size_t i = 0; i < mesh.size() && i < curled.size(); ++i)
        moved |= !Near(mesh[i].y, curled[i].y) || !Near(mesh[i].z, curled[i].z);
    Check(moved, "analog trigger and squeeze curl proxy fingers");
    Eye invalid = eye;
    invalid.pose.orientation.w = 0;
    Check(BuildMesh(invalid, hands, 120, true).empty(), "invalid eye quaternion rejected");
    invalid = eye;
    invalid.angleRight = invalid.angleLeft;
    Check(BuildMesh(invalid, hands, 120, true).empty(), "degenerate projection rejected");
    hands[0].grip.position.x = std::numeric_limits<float>::quiet_NaN();
    Check(!BuildMesh(eye, hands, 120, true).empty(), "nonfinite hand does not poison valid hand");
    std::printf("Hands math checks passed: %u\n", checks);
}
