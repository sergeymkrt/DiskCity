// Рендер города через BambouI NativeSurface в режиме GPU_COMMANDS.
// Здания лежат в storage-буфере, за кадр обновляется только блок камеры.
#include <diskcity/scene.hpp>

#include <bamboo/native/native_surface_c.h>

#include <cstdio>
#include <cstring>
#include <new>

namespace diskcity::scene {
namespace {

constexpr const char* kShader = R"WGSL(
struct Globals {
    view_proj: mat4x4<f32>,
    eye: vec4<f32>,     // xyz, w = плотность тумана
    fog: vec4<f32>,
};
struct Box {
    center: vec2<f32>,
    size: vec2<f32>,
    height: f32,
    base: f32,
    color: u32,
    reserved: u32,
};
@group(0) @binding(0) var<uniform> g: Globals;
@group(0) @binding(1) var<storage, read> boxes: array<Box>;

struct VSOut {
    @builtin(position) position: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) uv: vec2<f32>,                       // мировые единицы от края грани
    @location(2) @interpolate(flat) face: vec2<f32>,  // размер грани
    @location(3) @interpolate(flat) normal: vec3<f32>,
    @location(4) @interpolate(flat) color: vec3<f32>,
};

// С любой точки видно не больше трёх граней коробки: по одной на ось.
// Рисуем только их, 18 вершин вместо 36.
@vertex
fn vs_main(@builtin(vertex_index) vi: u32, @builtin(instance_index) ii: u32) -> VSOut {
    let b = boxes[ii];
    let half_size = vec3<f32>(b.size.x, b.height, b.size.y) * 0.5;
    let center = vec3<f32>(b.center.x, b.base + half_size.y, b.center.y);
    let side = select(vec3<f32>(-1.0), vec3<f32>(1.0), g.eye.xyz > center);

    let axis = vi / 6u;
    var corners = array<vec2<f32>, 6>(
        vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0), vec2<f32>(1.0, 1.0),
        vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 1.0), vec2<f32>(0.0, 1.0));
    let c = corners[vi % 6u];
    let s = c * 2.0 - 1.0;

    var local: vec3<f32>;
    var normal: vec3<f32>;
    var face: vec2<f32>;
    if (axis == 0u) {
        local = vec3<f32>(side.x, s.y, s.x);
        normal = vec3<f32>(side.x, 0.0, 0.0);
        face = vec2<f32>(b.size.y, b.height);
    } else if (axis == 1u) {
        local = vec3<f32>(s.x, side.y, s.y);
        normal = vec3<f32>(0.0, side.y, 0.0);
        face = b.size;
    } else {
        local = vec3<f32>(s.x, s.y, side.z);
        normal = vec3<f32>(0.0, 0.0, side.z);
        face = vec2<f32>(b.size.x, b.height);
    }

    var out: VSOut;
    out.world = center + local * half_size;
    out.position = g.view_proj * vec4<f32>(out.world, 1.0);
    out.uv = c * face;
    out.face = face;
    out.normal = normal;
    out.color = unpack4x8unorm(b.color).rgb;
    return out;
}

@fragment
fn fs_main(in: VSOut) -> @location(0) vec4<f32> {
    let light = normalize(vec3<f32>(0.45, 0.8, 0.3));
    let diffuse = 0.35 + 0.65 * max(dot(in.normal, light), 0.0);
    let to_edge = min(in.uv, in.face - in.uv);
    let aa = max(fwidth(in.uv), vec2<f32>(1e-5));
    let line = 1.0 - smoothstep(0.0, 1.5, min(to_edge.x / aa.x, to_edge.y / aa.y));
    // Вдали грань меньше пары пикселей: контур гасим, иначе он забьёт цвет.
    let visible = smoothstep(3.0, 14.0, min(in.face.x / aa.x, in.face.y / aa.y));
    var color = in.color * diffuse + in.color * line * visible * 0.6;
    let fog = 1.0 - exp(-distance(in.world, g.eye.xyz) * g.eye.w);
    color = mix(color, g.fog.rgb, clamp(fog, 0.0, 1.0));
    return vec4<f32>(color, 1.0);
}
)WGSL";

struct Globals {
    float view_proj[16];
    float eye[4];
    float fog[4];
};
static_assert(sizeof(Globals) == 96);

struct State {
    std::vector<Box> boxes;
    bool boxes_dirty = true;
    Camera camera;
    Stats stats;
};
State& state() {
    static State s;
    return s;
}

using Host = bamboo_native_host_api;

struct Instance {
    Host host{};
    std::uint64_t generation = 0;
    bool ready = false;
    std::uint64_t shader = 0, layout = 0, pipeline = 0;
    std::uint64_t globals = 0, storage = 0, bind_group = 0;
    std::uint64_t storage_bytes = 0;
};

bamboo_native_result fail(char* error, size_t capacity, const char* what, const char* detail) {
    if (error && capacity) std::snprintf(error, capacity, "%s: %s", what, detail ? detail : "");
    return BAMBOO_NATIVE_ERROR_GPU;
}

bool create_pipeline(Instance& s, void* host, char* diag, size_t diag_size) {
    const auto& gpu = *s.host.gpu;
    s.shader = gpu.compile_shader(host, kShader, "diskcity", diag, diag_size);
    if (!s.shader) return false;

    bamboo_native_gpu_bind_group_layout_entry entries[2]{};
    for (std::uint32_t i = 0; i < 2; ++i) {
        entries[i].struct_size = sizeof(entries[i]);
        entries[i].binding = i;
        entries[i].storage_read_only = 1;
    }
    entries[0].visibility = BAMBOO_NATIVE_GPU_STAGE_VERTEX | BAMBOO_NATIVE_GPU_STAGE_FRAGMENT;
    entries[0].kind = BAMBOO_NATIVE_GPU_BINDING_UNIFORM_BUFFER;
    entries[0].min_binding_size = sizeof(Globals);
    entries[1].visibility = BAMBOO_NATIVE_GPU_STAGE_VERTEX;
    entries[1].kind = BAMBOO_NATIVE_GPU_BINDING_STORAGE_BUFFER;
    s.layout = gpu.create_bind_group_layout(host, entries, 2, "diskcity");

    bamboo_native_gpu_pipeline_desc pd{};
    pd.struct_size = sizeof(pd);
    pd.api_version = BAMBOO_NATIVE_ABI_VERSION;
    pd.shader = s.shader;
    pd.vertex_entry = "vs_main";
    pd.fragment_entry = "fs_main";
    pd.layouts[0] = s.layout;
    pd.layout_count = 1;
    pd.color_format = BAMBOO_NATIVE_GPU_FORMAT_RGBA8_UNORM;
    pd.blend = BAMBOO_NATIVE_GPU_BLEND_NONE;
    pd.topology = BAMBOO_NATIVE_GPU_TOPOLOGY_TRIANGLE_LIST;
    pd.cull_mode = BAMBOO_NATIVE_GPU_CULL_NONE; // задние грани не создаём вовсе
    pd.depth_enabled = 1;
    pd.depth_write = 1;
    pd.depth_compare = BAMBOO_NATIVE_GPU_COMPARE_LESS;
    pd.depth_format = BAMBOO_NATIVE_GPU_FORMAT_DEPTH32_FLOAT;
    pd.label = "diskcity boxes";
    s.pipeline = gpu.create_pipeline(host, &pd, diag, diag_size);

    s.globals = gpu.create_buffer(host, sizeof(Globals),
                                  BAMBOO_NATIVE_GPU_BUFFER_UNIFORM | BAMBOO_NATIVE_GPU_BUFFER_COPY_DST,
                                  "diskcity camera");
    return s.layout && s.pipeline && s.globals;
}

bool upload_boxes(Instance& s, void* host) {
    const auto& gpu = *s.host.gpu;
    State& st = state();
    const std::uint64_t bytes = st.boxes.size() * sizeof(Box);
    if (bytes > s.storage_bytes || !s.storage) {
        if (s.bind_group) gpu.destroy_bind_group(host, s.bind_group);
        if (s.storage) gpu.destroy_buffer(host, s.storage);
        s.bind_group = 0;
        s.storage_bytes = bytes > sizeof(Box) ? bytes : sizeof(Box);
        s.storage = gpu.create_buffer(host, s.storage_bytes,
                                      BAMBOO_NATIVE_GPU_BUFFER_STORAGE | BAMBOO_NATIVE_GPU_BUFFER_COPY_DST,
                                      "diskcity boxes");
        if (!s.storage) return false;
        bamboo_native_gpu_bind_group_entry entries[2]{};
        for (std::uint32_t i = 0; i < 2; ++i) {
            entries[i].struct_size = sizeof(entries[i]);
            entries[i].binding = i;
        }
        entries[0].kind = BAMBOO_NATIVE_GPU_BINDING_UNIFORM_BUFFER;
        entries[0].resource = s.globals;
        entries[0].size = sizeof(Globals);
        entries[1].kind = BAMBOO_NATIVE_GPU_BINDING_STORAGE_BUFFER;
        entries[1].resource = s.storage;
        entries[1].size = s.storage_bytes;
        s.bind_group = gpu.create_bind_group(host, s.layout, entries, 2, "diskcity");
        if (!s.bind_group) return false;
    }
    if (bytes && gpu.write_buffer(host, s.storage, 0, st.boxes.data(), bytes) != BAMBOO_NATIVE_OK)
        return false;
    st.boxes_dirty = false;
    ++st.stats.uploads;
    return true;
}

bamboo_native_result render_gpu(void* instance, const bamboo_native_gpu_frame* frame, char* error,
                                size_t capacity) {
    auto& s = *static_cast<Instance*>(instance);
    State& st = state();
    const auto& gpu = *s.host.gpu;
    void* host = frame->host;

    // Новое устройство: прежние дескрипторы принадлежали старому, хост их уже
    // освободил.
    if (!s.ready || s.generation != frame->device_generation) {
        const Host keep = s.host;
        s = Instance{};
        s.host = keep;
        char diag[1024] = {};
        if (!create_pipeline(s, host, diag, sizeof(diag)))
            return fail(error, capacity, "pipeline", diag[0] ? diag : gpu.last_error(host));
        s.generation = frame->device_generation;
        s.ready = true;
        st.boxes_dirty = true;
    }
    if (st.boxes_dirty && !upload_boxes(s, host))
        return fail(error, capacity, "boxes", gpu.last_error(host));

    const float aspect = float(frame->target_width) / float(frame->target_height);
    const Mat4 vp = st.camera.view_projection(aspect);
    const Vec3 eye = st.camera.eye();
    Globals g{};
    std::memcpy(g.view_proj, vp.m, sizeof(g.view_proj));
    g.eye[0] = eye.x;
    g.eye[1] = eye.y;
    g.eye[2] = eye.z;
    g.eye[3] = 0.25f / (st.camera.distance + 300.0f);
    g.fog[0] = 0.035f;
    g.fog[1] = 0.04f;
    g.fog[2] = 0.09f;
    g.fog[3] = 1.0f;
    if (gpu.write_buffer(host, s.globals, 0, &g, sizeof(g)) != BAMBOO_NATIVE_OK)
        return fail(error, capacity, "camera", gpu.last_error(host));

    bamboo_native_gpu_render_pass_desc rp{};
    rp.struct_size = sizeof(rp);
    rp.api_version = BAMBOO_NATIVE_ABI_VERSION;
    rp.color_load = BAMBOO_NATIVE_GPU_LOAD_CLEAR;
    rp.clear_r = g.fog[0];
    rp.clear_g = g.fog[1];
    rp.clear_b = g.fog[2];
    rp.clear_a = 1.0f;
    rp.depth_load = BAMBOO_NATIVE_GPU_LOAD_CLEAR;
    rp.depth_clear = 1.0f;
    rp.has_depth = 1;
    const auto pass = gpu.begin_render_pass(host, frame->encoder, frame->target, &rp);
    if (!pass) return fail(error, capacity, "render pass", gpu.last_error(host));
    if (!st.boxes.empty()) {
        gpu.render_pass_set_pipeline(host, pass, s.pipeline);
        gpu.render_pass_set_bind_group(host, pass, 0, s.bind_group);
        gpu.render_pass_draw(host, pass, 18, std::uint32_t(st.boxes.size()), 0, 0);
    }
    gpu.end_render_pass(host, pass);

    ++st.stats.frames;
    st.stats.boxes = std::uint32_t(st.boxes.size());
    st.stats.pixel_width = frame->target_width;
    st.stats.pixel_height = frame->target_height;
    return BAMBOO_NATIVE_OK;
}

bamboo_native_result create(const Host* host, const bamboo_native_surface_config*, void** out,
                            char* error, size_t capacity) {
    if (!host || !host->gpu) return fail(error, capacity, "create", "no GPU command API");
    auto* s = new (std::nothrow) Instance{};
    if (!s) return fail(error, capacity, "create", "out of memory");
    s->host = *host;
    *out = s;
    return BAMBOO_NATIVE_OK;
}
void destroy(void* instance) { delete static_cast<Instance*>(instance); }

bamboo_native_result paint(void*, const bamboo_native_frame_request*, bamboo_native_frame* out,
                           char*, size_t) {
    out->kind = BAMBOO_NATIVE_MODE_GPU_COMMANDS;
    out->premultiplied = 1;
    return BAMBOO_NATIVE_OK;
}

const bamboo_native_plugin_api& plugin_api() {
    static const bamboo_native_plugin_api api = [] {
        bamboo_native_plugin_api a{};
        a.struct_size = sizeof(a);
        a.api_version = BAMBOO_NATIVE_ABI_VERSION;
        a.create = create;
        a.destroy = destroy;
        a.paint = paint;
        a.render_gpu = render_gpu;
        return a;
    }();
    return api;
}

} // namespace

void set_boxes(std::vector<Box> boxes) {
    state().boxes = std::move(boxes);
    state().boxes_dirty = true;
}
void set_camera(const Camera& camera) { state().camera = camera; }
Stats stats() { return state().stats; }

const char* module_name() {
#if defined(_WIN32)
    return "diskcity_scene.dll";
#else
    return "libdiskcity_scene.so";
#endif
}

} // namespace diskcity::scene

extern "C" BAMBOO_NATIVE_PLUGIN_EXPORT bamboo_native_result
bamboo_native_plugin_query(uint32_t host_abi_version, bamboo_native_plugin_metadata* out) {
    if (!out) return BAMBOO_NATIVE_ERROR_INVALID_ARGUMENT;
    if (host_abi_version != BAMBOO_NATIVE_ABI_VERSION) return BAMBOO_NATIVE_ERROR_ABI_MISMATCH;
    out->struct_size = sizeof(*out);
    out->api_version = BAMBOO_NATIVE_ABI_VERSION;
    out->id = "diskcity_scene";
    out->name = "DiskCity scene";
    out->version = "0.0.1";
    out->description = "Instanced city renderer";
    out->supported_modes = BAMBOO_NATIVE_MODE_GPU_COMMANDS;
    out->flags = BAMBOO_NATIVE_PLUGIN_FLAG_PREMULTIPLIED;
    out->api = &diskcity::scene::plugin_api();
    return BAMBOO_NATIVE_OK;
}
