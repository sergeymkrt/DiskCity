// Рендер города через BambouI NativeSurface в режиме GPU_COMMANDS.
// Коробки лежат в storage-буфере. При движении камеры обновляются только блок
// камеры и список номеров видимых коробок.
#include <diskcity/lod.hpp>
#include <diskcity/scene.hpp>

#include "shaders.hpp"

#include <bamboo/native/native_surface_c.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <utility>

namespace diskcity::scene {
namespace {

struct Globals {
    float view_proj[16];
    float eye[4], right[4], up[4], forward[4];
    std::uint32_t marks[4];
    float fall_plan[4], fall_side[4], fall_grid[4], fall_color[4];
};
static_assert(sizeof(Globals) == 208);

constexpr int kHalos = 5; // ступени ореола: половина кадра, четверть и так далее

struct State {
    std::vector<Box> boxes;
    std::vector<Cluster> clusters;
    bool boxes_dirty = true;
    Camera camera;
    std::uint32_t hovered = kNoBox, selected = kNoBox;
    Effects effects;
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
    std::uint64_t layout = 0, box = 0, sky = 0, chunk = 0, ring = 0;
    std::uint64_t post_layout = 0, sampler = 0, bright = 0, down = 0, up = 0, final = 0;
    std::uint64_t globals = 0, storage = 0, visible = 0, bind_group = 0;
    std::size_t capacity = 0; // на сколько коробок хватает буферов
    std::vector<std::uint32_t> draw;

    // Кадр рисуется в свою текстуру со сглаживанием 4x, из неё получается ореол.
    struct Image {
        std::uint64_t texture = 0, view = 0;
    };
    Image scene, halo[kHalos];
    std::uint64_t read_scene = 0, read_halo[kHalos]{}, read_both = 0;
    std::uint32_t width = 0, height = 0;
};

bamboo_native_result fail(char* error, size_t capacity, const char* what, const char* detail) {
    if (error && capacity) std::snprintf(error, capacity, "%s: %s", what, detail ? detail : "");
    return BAMBOO_NATIVE_ERROR_GPU;
}

bool create_pipelines(Instance& s, void* host, char* diag, size_t diag_size) {
    const auto& gpu = *s.host.gpu;
    const auto city = gpu.compile_shader(host, kCityShader, "diskcity", diag, diag_size);
    if (!city) return false;
    const auto glow = gpu.compile_shader(host, kGlowShader, "diskcity glow", diag, diag_size);
    if (!glow) return false;

    bamboo_native_gpu_bind_group_layout_entry entries[3]{};
    for (std::uint32_t i = 0; i < 3; ++i) {
        entries[i].struct_size = sizeof(entries[i]);
        entries[i].binding = i;
        entries[i].storage_read_only = 1;
        entries[i].visibility = BAMBOO_NATIVE_GPU_STAGE_VERTEX;
        entries[i].kind = BAMBOO_NATIVE_GPU_BINDING_STORAGE_BUFFER;
    }
    entries[0].visibility = BAMBOO_NATIVE_GPU_STAGE_VERTEX | BAMBOO_NATIVE_GPU_STAGE_FRAGMENT;
    entries[0].kind = BAMBOO_NATIVE_GPU_BINDING_UNIFORM_BUFFER;
    entries[0].min_binding_size = sizeof(Globals);
    s.layout = gpu.create_bind_group_layout(host, entries, 3, "diskcity");
    for (auto& e : entries) {
        e.visibility = BAMBOO_NATIVE_GPU_STAGE_FRAGMENT;
        e.kind = BAMBOO_NATIVE_GPU_BINDING_TEXTURE;
        e.min_binding_size = 0;
    }
    entries[0].kind = BAMBOO_NATIVE_GPU_BINDING_SAMPLER;
    s.post_layout = gpu.create_bind_group_layout(host, entries, 3, "diskcity glow");
    s.sampler = gpu.create_sampler(host, BAMBOO_NATIVE_GPU_FILTER_LINEAR, BAMBOO_NATIVE_GPU_FILTER_LINEAR,
                                   BAMBOO_NATIVE_GPU_ADDRESS_CLAMP_TO_EDGE, BAMBOO_NATIVE_GPU_ADDRESS_CLAMP_TO_EDGE);

    bamboo_native_gpu_pipeline_desc pd{};
    pd.struct_size = sizeof(pd);
    pd.api_version = BAMBOO_NATIVE_ABI_VERSION;
    pd.layout_count = 1;
    pd.topology = BAMBOO_NATIVE_GPU_TOPOLOGY_TRIANGLE_LIST;
    pd.cull_mode = BAMBOO_NATIVE_GPU_CULL_NONE; // задние грани не создаём вовсе
    pd.depth_format = BAMBOO_NATIVE_GPU_FORMAT_DEPTH32_FLOAT;
    const auto make = [&](const char* label, const char* vertex, const char* fragment, std::uint32_t blend) {
        pd.label = label;
        pd.vertex_entry = vertex;
        pd.fragment_entry = fragment;
        pd.blend = blend;
        return gpu.create_pipeline(host, &pd, diag, diag_size);
    };
    pd.shader = city;
    pd.layouts[0] = s.layout;
    pd.color_format = BAMBOO_NATIVE_GPU_FORMAT_RGBA8_UNORM;
    pd.sample_count = 4;
    pd.depth_enabled = 1;
    pd.depth_write = 1;
    pd.depth_compare = BAMBOO_NATIVE_GPU_COMPARE_LESS;
    s.box = make("diskcity boxes", "vs_box", "fs_box", BAMBOO_NATIVE_GPU_BLEND_NONE);
    s.chunk = make("diskcity chunks", "vs_chunk", "fs_chunk", BAMBOO_NATIVE_GPU_BLEND_NONE);
    pd.depth_write = 0;
    s.ring = make("diskcity ring", "vs_ring", "fs_ring", BAMBOO_NATIVE_GPU_BLEND_ADDITIVE);
    pd.depth_compare = BAMBOO_NATIVE_GPU_COMPARE_LESS_EQUAL; // небо ровно на дальней границе
    s.sky = make("diskcity sky", "vs_sky", "fs_sky", BAMBOO_NATIVE_GPU_BLEND_NONE);

    pd.shader = glow;
    pd.layouts[0] = s.post_layout;
    pd.sample_count = 1;
    pd.depth_enabled = 0;
    s.final = make("diskcity final", "vs_full", "fs_final", BAMBOO_NATIVE_GPU_BLEND_NONE);
    pd.color_format = BAMBOO_NATIVE_GPU_FORMAT_RGBA16_FLOAT;
    s.bright = make("diskcity bright", "vs_full", "fs_bright", BAMBOO_NATIVE_GPU_BLEND_NONE);
    s.down = make("diskcity down", "vs_full", "fs_down", BAMBOO_NATIVE_GPU_BLEND_NONE);
    s.up = make("diskcity up", "vs_full", "fs_up", BAMBOO_NATIVE_GPU_BLEND_ADDITIVE);

    s.globals = gpu.create_buffer(host, sizeof(Globals),
                                  BAMBOO_NATIVE_GPU_BUFFER_UNIFORM | BAMBOO_NATIVE_GPU_BUFFER_COPY_DST,
                                  "diskcity camera");
    return s.layout && s.post_layout && s.sampler && s.globals && s.box && s.chunk && s.ring && s.sky &&
           s.final && s.bright && s.down && s.up;
}

// Текстуры кадра. Пересоздаются, когда меняется размер окна.
bool resize(Instance& s, void* host, std::uint32_t width, std::uint32_t height) {
    if (s.width == width && s.height == height) return true;
    const auto& gpu = *s.host.gpu;
    for (std::uint64_t* group : {&s.read_scene, &s.read_both}) gpu.destroy_bind_group(host, std::exchange(*group, 0));
    for (std::uint64_t& group : s.read_halo) gpu.destroy_bind_group(host, std::exchange(group, 0));
    const auto image = [&](Instance::Image& i, std::uint32_t w, std::uint32_t h, std::uint32_t format,
                           std::uint32_t extra) {
        gpu.destroy_texture_view(host, i.view);
        gpu.destroy_texture(host, i.texture);
        i.texture = gpu.create_texture(host, std::max(w, 1u), std::max(h, 1u), format,
                                       BAMBOO_NATIVE_GPU_TEXTURE_RENDER_ATTACHMENT |
                                           BAMBOO_NATIVE_GPU_TEXTURE_TEXTURE_BINDING | extra,
                                       "diskcity frame");
        i.view = i.texture ? gpu.create_texture_view(host, i.texture) : 0;
        return i.view != 0;
    };
    const auto reads = [&](std::uint64_t first, std::uint64_t second) {
        bamboo_native_gpu_bind_group_entry e[3]{};
        for (std::uint32_t i = 0; i < 3; ++i) {
            e[i].struct_size = sizeof(e[i]);
            e[i].binding = i;
            e[i].kind = i ? BAMBOO_NATIVE_GPU_BINDING_TEXTURE : BAMBOO_NATIVE_GPU_BINDING_SAMPLER;
        }
        e[0].resource = s.sampler;
        e[1].resource = first;
        e[2].resource = second;
        return gpu.create_bind_group(host, s.post_layout, e, 3, "diskcity glow");
    };
    s.width = 0; // пока не всё готово, размер не подтверждаем
    if (!image(s.scene, width, height, BAMBOO_NATIVE_GPU_FORMAT_RGBA8_UNORM, BAMBOO_NATIVE_GPU_TEXTURE_MSAA4_DEPTH))
        return false;
    if (!(s.read_scene = reads(s.scene.view, s.scene.view))) return false;
    for (int i = 0; i < kHalos; ++i) {
        if (!image(s.halo[i], width >> (i + 1), height >> (i + 1), BAMBOO_NATIVE_GPU_FORMAT_RGBA16_FLOAT, 0))
            return false;
        if (!(s.read_halo[i] = reads(s.halo[i].view, s.halo[i].view))) return false;
    }
    if (!(s.read_both = reads(s.scene.view, s.halo[0].view))) return false;
    s.width = width;
    s.height = height;
    return true;
}

// На сколько обломков разделить здание: примерно кубики, всего около трёхсот.
void chunk_grid(const Box& b, float (&n)[4]) {
    const float side = std::max(std::cbrt(b.width * b.height * b.depth / 300.0f), 1e-6f);
    const auto count = [&](float size) { return std::clamp(std::round(size / side), 1.0f, 20.0f); };
    n[0] = count(b.width);
    n[1] = count(b.height);
    n[2] = count(b.depth);
}

bool upload_boxes(Instance& s, void* host) {
    const auto& gpu = *s.host.gpu;
    State& st = state();
    if (st.boxes.size() > s.capacity || !s.bind_group) {
        if (s.bind_group) gpu.destroy_bind_group(host, s.bind_group);
        if (s.storage) gpu.destroy_buffer(host, s.storage);
        if (s.visible) gpu.destroy_buffer(host, s.visible);
        s.bind_group = 0;
        s.capacity = st.boxes.empty() ? 1 : st.boxes.size();
        const auto storage = [&](std::uint64_t bytes, const char* label) {
            return gpu.create_buffer(
                host, bytes, BAMBOO_NATIVE_GPU_BUFFER_STORAGE | BAMBOO_NATIVE_GPU_BUFFER_COPY_DST, label);
        };
        s.storage = storage(s.capacity * sizeof(Box), "diskcity boxes");
        s.visible = storage(s.capacity * sizeof(std::uint32_t), "diskcity visible");
        if (!s.storage || !s.visible) return false;
        bamboo_native_gpu_bind_group_entry entries[3]{};
        for (std::uint32_t i = 0; i < 3; ++i) {
            entries[i].struct_size = sizeof(entries[i]);
            entries[i].binding = i;
            entries[i].kind = i ? BAMBOO_NATIVE_GPU_BINDING_STORAGE_BUFFER
                                : BAMBOO_NATIVE_GPU_BINDING_UNIFORM_BUFFER;
        }
        entries[0].resource = s.globals;
        entries[0].size = sizeof(Globals);
        entries[1].resource = s.storage;
        entries[1].size = s.capacity * sizeof(Box);
        entries[2].resource = s.visible;
        entries[2].size = s.capacity * sizeof(std::uint32_t);
        s.bind_group = gpu.create_bind_group(host, s.layout, entries, 3, "diskcity");
        if (!s.bind_group) return false;
    }
    if (!st.boxes.empty()) {
        if (gpu.write_buffer(host, s.storage, 0, st.boxes.data(), st.boxes.size() * sizeof(Box)) !=
            BAMBOO_NATIVE_OK)
            return false;
        ++st.stats.uploads;
    }
    st.boxes_dirty = false;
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
        if (!create_pipelines(s, host, diag, sizeof(diag)))
            return fail(error, capacity, "pipeline", diag[0] ? diag : gpu.last_error(host));
        s.generation = frame->device_generation;
        s.ready = true;
        st.boxes_dirty = true;
    }
    if (st.boxes_dirty && !upload_boxes(s, host))
        return fail(error, capacity, "boxes", gpu.last_error(host));

    if (!resize(s, host, frame->target_width, frame->target_height))
        return fail(error, capacity, "frame textures", gpu.last_error(host));

    const float aspect = float(frame->target_width) / float(frame->target_height);
    const Mat4 vp = st.camera.view_projection(aspect);
    const Vec3 eye = st.camera.eye();
    Globals g{};
    std::memcpy(g.view_proj, vp.m, sizeof(g.view_proj));
    g.eye[0] = eye.x;
    g.eye[1] = eye.y;
    g.eye[2] = eye.z;
    g.eye[3] = 0.25f / (st.camera.distance + 300.0f);
    const auto [right, up, forward] = st.camera.basis();
    const float tangent = std::tan(st.camera.fov_y * 0.5f);
    const auto put = [](float (&to)[4], Vec3 v, float w) { to[0] = v.x, to[1] = v.y, to[2] = v.z, to[3] = w; };
    put(g.right, right, tangent * aspect);
    put(g.up, up, tangent);
    put(g.forward, forward, st.effects.grown);
    g.marks[0] = st.hovered;
    g.marks[1] = st.selected;
    g.marks[2] = st.effects.hidden;
    const bool falling = st.effects.falling > 0 && st.effects.falling < 1;
    std::uint32_t chunks = 0;
    if (falling) {
        const Box& b = st.effects.ruin;
        g.fall_plan[0] = b.x, g.fall_plan[1] = b.z, g.fall_plan[2] = b.width, g.fall_plan[3] = b.depth;
        g.fall_side[0] = b.base, g.fall_side[1] = b.height, g.fall_side[2] = st.effects.falling;
        chunk_grid(b, g.fall_grid);
        chunks = std::uint32_t(g.fall_grid[0] * g.fall_grid[1] * g.fall_grid[2]);
        for (int i = 0; i < 4; ++i) g.fall_color[i] = float(b.color >> (8 * i) & 255) / 255;
    }
    select_visible(st.clusters, st.camera, float(frame->target_width), float(frame->target_height),
                   s.draw);
    if (!s.draw.empty() && gpu.write_buffer(host, s.visible, 0, s.draw.data(),
                                            s.draw.size() * sizeof(std::uint32_t)) != BAMBOO_NATIVE_OK)
        return fail(error, capacity, "visible", gpu.last_error(host));
    if (gpu.write_buffer(host, s.globals, 0, &g, sizeof(g)) != BAMBOO_NATIVE_OK)
        return fail(error, capacity, "camera", gpu.last_error(host));

    bamboo_native_gpu_render_pass_desc rp{};
    rp.struct_size = sizeof(rp);
    rp.api_version = BAMBOO_NATIVE_ABI_VERSION;
    rp.color_load = BAMBOO_NATIVE_GPU_LOAD_CLEAR;
    rp.clear_a = 1.0f;
    rp.depth_load = BAMBOO_NATIVE_GPU_LOAD_CLEAR;
    rp.depth_clear = 1.0f;
    rp.has_depth = 1;
    auto pass = gpu.begin_render_pass(host, frame->encoder, s.scene.texture, &rp);
    if (!pass) return fail(error, capacity, "render pass", gpu.last_error(host));
    const auto draw = [&](std::uint64_t pipeline, std::uint32_t vertices, std::uint32_t count) {
        if (!count) return;
        gpu.render_pass_set_pipeline(host, pass, pipeline);
        gpu.render_pass_draw(host, pass, vertices, count, 0, 0);
    };
    gpu.render_pass_set_bind_group(host, pass, 0, s.bind_group);
    draw(s.box, 18, std::uint32_t(s.draw.size()));
    draw(s.chunk, 36, chunks);
    draw(s.sky, 3, 1);
    draw(s.ring, 6, falling ? 1 : 0);
    gpu.end_render_pass(host, pass);

    // Каждый приём читает одну текстуру и рисует на весь размер другой.
    rp.has_depth = 0;
    const auto full = [&](std::uint64_t target, std::uint64_t pipeline, std::uint64_t source) {
        pass = gpu.begin_render_pass(host, frame->encoder, target, &rp);
        if (!pass) return false;
        gpu.render_pass_set_bind_group(host, pass, 0, source);
        draw(pipeline, 3, 1);
        gpu.end_render_pass(host, pass);
        return true;
    };
    bool ok = full(s.halo[0].texture, s.bright, s.read_scene);
    for (int i = 1; i < kHalos; ++i) ok = ok && full(s.halo[i].texture, s.down, s.read_halo[i - 1]);
    rp.color_load = BAMBOO_NATIVE_GPU_LOAD_LOAD;
    for (int i = kHalos - 1; i > 0; --i) ok = ok && full(s.halo[i - 1].texture, s.up, s.read_halo[i]);
    rp.color_load = BAMBOO_NATIVE_GPU_LOAD_CLEAR;
    ok = ok && full(frame->target, s.final, s.read_both);
    if (!ok) return fail(error, capacity, "glow", gpu.last_error(host));

    ++st.stats.frames;
    st.stats.boxes = std::uint32_t(s.draw.size());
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

void set_city(std::vector<Box> boxes, std::vector<Cluster> clusters) {
    state().boxes = std::move(boxes);
    state().clusters = std::move(clusters);
    state().boxes_dirty = true;
}
void set_effects(const Effects& effects) { state().effects = effects; }
void set_marks(std::uint32_t hovered, std::uint32_t selected) {
    state().hovered = hovered;
    state().selected = selected;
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
