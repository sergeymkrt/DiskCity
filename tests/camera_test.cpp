#include <diskcity/camera.hpp>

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
    zoomed.zoom_at(0.5f, 900, 600, w, h);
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

    int steps = 0;
    Camera a = c;
    while (a.approach(zoomed, 0.016f) && steps < 1000) ++steps;
    check(steps < 120, "smooth motion finishes, so idle frames stop");
    return failures;
}
