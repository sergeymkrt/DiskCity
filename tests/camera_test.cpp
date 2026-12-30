#include <diskcity/camera.hpp>

#include <algorithm>
#include <cstdio>

using namespace diskcity;

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
static bool near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// Проекция точки мира в пиксели через матрицу, независимо от Camera::ray.
static void project(const Camera& c, Vec3 p, float w, float h, float& x, float& y, float& z) {
    const Mat4 m = c.view_projection(w / h);
    float r[4];
    for (int i = 0; i < 4; ++i) r[i] = m.m[i] * p.x + m.m[4 + i] * p.y + m.m[8 + i] * p.z + m.m[12 + i];
    x = (r[0] / r[3] * 0.5f + 0.5f) * w;
    y = (0.5f - r[1] / r[3] * 0.5f) * h;
    z = r[2] / r[3];
}

int main() {
    const float w = 1280, h = 800;
    Camera c;
    c.target = {30, 0, -12};
    float x, y, z;

    project(c, c.target, w, h, x, y, z);
    check(near(x, 640, 0.1f) && near(y, 400, 0.1f), "target is projected to the window centre");
    check(z > 0 && z < 1, "target depth is inside 0..1");

    const auto g = c.ground_at(900, 600, w, h);
    check(g.has_value(), "cursor below horizon hits the ground");
    project(c, *g, w, h, x, y, z);
    check(near(x, 900, 0.2f) && near(y, 600, 0.2f), "ray and matrix agree");

    Camera zoomed = c;
    zoomed.zoom_to(0.5f, *g);
    project(zoomed, *g, w, h, x, y, z);
    check(near(x, 900, 0.3f) && near(y, 600, 0.3f), "zoom keeps the point under the cursor");
    check(near(zoomed.distance, c.distance * 0.5f, 0.01f), "zoom halves the distance");

    Camera mid = c;
    mid.approach(zoomed, 0.016f);
    project(mid, *g, w, h, x, y, z);
    check(near(x, 900, 0.3f) && near(y, 600, 0.3f), "point stays put in the middle of smooth zoom");

    Camera panned = c;
    panned.pan(900, 600, 700, 500, w, h);
    project(panned, *g, w, h, x, y, z);
    check(near(x, 700, 0.3f) && near(y, 500, 0.3f), "pan keeps the grabbed point under the cursor");

    Camera low = c;
    low.rotate(0, -10000);
    check(low.pitch == Camera::kMinPitch, "pitch is clamped above the ground");
    check(!low.ground_at(640, 0, w, h).has_value(), "sky does not hit the ground");

    // Крыша высокого дома: и зум, и сдвиг держат под курсором её, а не землю за ней.
    const Vec3 roof{60, 80, 10};
    project(c, roof, w, h, x, y, z);
    const float rx = x, ry = y;
    Camera closer = c;
    closer.zoom_to(0.3f, roof);
    project(closer, roof, w, h, x, y, z);
    check(near(x, rx, 0.5f) && near(y, ry, 0.5f), "zoom keeps a roof under the cursor");
    check(closer.target.y == 0, "orbit point stays on the ground");
    Camera very = c;
    for (int i = 0; i < 200; ++i) very.zoom_to(0.5f, roof);
    const Vec3 gap = very.eye() - roof;
    check(near(std::sqrt(dot(gap, gap)), very.min_distance, 0.05f), "zoom stops before the roof");
    for (int i = 0; i < 200; ++i) very.zoom_to(2.0f, roof);
    check(near(very.distance, very.max_distance, very.max_distance * 0.01f), "zoom out is limited");
    Camera dragged = c;
    dragged.pan(rx, ry, rx - 150, ry + 60, w, h, roof.y);
    project(dragged, roof, w, h, x, y, z);
    check(near(x, rx - 150, 0.5f) && near(y, ry + 60, 0.5f), "pan keeps a grabbed roof");
    Camera sky = low;
    sky.pan(640, 0, 700, 0, w, h);
    check(!near(sky.target.x, low.target.x, 0.01f), "dragging the sky still moves the city");

    Camera walker = c;
    walker.walk(0, 50);
    project(c, walker.target, w, h, x, y, z);
    check(near(x, 640, 0.5f) && y < 400, "walking forward goes up the screen");
    walker = c;
    walker.walk(50, 0);
    project(c, walker.target, w, h, x, y, z);
    check(x > 640 && near(y, 400, 0.5f), "walking right goes right on the screen");
    walker.bound = 100;
    for (int i = 0; i < 50; ++i) walker.walk(50, 50);
    check(std::fabs(walker.target.x) <= 100 && std::fabs(walker.target.z) <= 100, "city edge stops walking");

    // Полёт: начинается и кончается где надо, без рывков, поднимается по дороге.
    Camera far_away = c;
    far_away.target = {-400, 0, 350};
    far_away.distance = 20;
    far_away.yaw = c.yaw + 6;
    Camera near_by = c;
    near_by.distance = 25;
    Flight flight;
    flight.start(near_by, far_away);
    Camera now = near_by, before = near_by;
    float highest = 0, jump = 0;
    int frames = 0;
    while (flight.active() && frames < 1000) {
        now = flight.advance(1.0 / 60);
        const Vec3 d = now.target - before.target;
        jump = std::max(jump, std::sqrt(dot(d, d)) / before.distance);
        highest = std::max(highest, now.distance);
        before = now;
        ++frames;
    }
    check(near(now.target.x, -400, 1e-3f) && now.distance == 20, "flight arrives");
    check(near(std::remainder(now.yaw - far_away.yaw, 2 * Camera::kPi), 0, 1e-3f) &&
              std::fabs(now.yaw - near_by.yaw) < Camera::kPi,
          "flight turns the short way");
    check(highest > 100 && jump < 0.2f, "flight rises and moves smoothly");
    check(frames >= 30 && frames <= 121, "flight takes 0.5 to 2 seconds");
    flight.start(c, zoomed);
    while (flight.active()) now = flight.advance(0.01);
    check(now.distance == zoomed.distance, "short flight arrives");

    int steps = 0;
    Camera a = c;
    while (a.approach(zoomed, 0.016f) && steps < 1000) ++steps;
    check(steps < 120, "smooth motion finishes, so idle frames stop");
    return failures;
}
