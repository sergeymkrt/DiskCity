// Шейдеры города. Времени в них нет нарочно: картинка зависит только от камеры
// и от хода анимаций, поэтому неподвижный город не нужно перерисовывать.
#pragma once

namespace diskcity::scene {

// Город, небо и обломки. В альфе лежит сила свечения: по ней потом строится ореол.
inline constexpr const char* kCityShader = R"WGSL(
struct Globals {
    view_proj: mat4x4<f32>,
    eye: vec4<f32>,        // w: плотность тумана
    right: vec4<f32>,      // w: тангенс половины угла по горизонтали
    up: vec4<f32>,         // w: то же по вертикали
    forward: vec4<f32>,    // w: сколько города уже выросло, 0..1
    marks: vec4<u32>,      // под курсором, выбранная, спрятанная
    fall_plan: vec4<f32>,  // рушится здание: центр x, z, ширина, глубина
    fall_side: vec4<f32>,  // основание, высота, ход разрушения 0..1
    fall_grid: vec4<f32>,  // на сколько обломков поделено по x, y, z
    fall_color: vec4<f32>,
};
struct Box {
    center: vec2<f32>,
    size: vec2<f32>,
    height: f32,
    base: f32,
    color: u32,
    look: u32,             // 1 плита, с восьмого бита случайное число
};
@group(0) @binding(0) var<uniform> g: Globals;
@group(0) @binding(1) var<storage, read> boxes: array<Box>;
@group(0) @binding(2) var<storage, read> visible: array<u32>;

const TAU = 6.2831853;
const GROUND = -2.0;       // низ плиты города
const HALF_CITY = 500.0;

fn hash1(p: f32) -> f32 {
    let q = fract(p * 0.1031);
    let r = q * (q + 33.33);
    return fract(2.0 * r * r);
}
fn hash3(p: vec3<f32>) -> f32 {
    var q = fract(p * 0.1031);
    q += dot(q, q.zyx + 31.32);
    return fract((q.x + q.y) * q.z);
}
fn noise2(p: vec2<f32>, seed: f32) -> f32 {
    let i = floor(p);
    let f = fract(p);
    let s = f * f * (3.0 - 2.0 * f);
    let a = hash3(vec3<f32>(i, seed));
    let b = hash3(vec3<f32>(i + vec2<f32>(1.0, 0.0), seed));
    let c = hash3(vec3<f32>(i + vec2<f32>(0.0, 1.0), seed));
    let d = hash3(vec3<f32>(i + vec2<f32>(1.0, 1.0), seed));
    return mix(mix(a, b, s.x), mix(c, d, s.x), s.y);
}
// Радуга, как на компакт-диске.
fn hologram(t: f32) -> vec3<f32> {
    return 0.55 + 0.45 * cos(TAU * (vec3<f32>(t) + vec3<f32>(0.0, 0.36, 0.62)));
}
// Дымка у горизонта: в неё же уходит дальний край города.
fn haze(dir: vec3<f32>) -> vec3<f32> {
    let side = 0.5 + 0.5 * dir.x;
    return mix(vec3<f32>(0.060, 0.050, 0.150), vec3<f32>(0.135, 0.055, 0.180), side);
}
// Тёмные переходы без ступенек.
fn dither(pixel: vec4<f32>) -> f32 {
    return (fract(52.9829189 * fract(dot(pixel.xy, vec2<f32>(0.06711056, 0.00583715)))) - 0.5) / 255.0;
}
fn fogged(color: vec3<f32>, world: vec3<f32>) -> vec4<f32> { // w: сколько осталось видно
    let way = world - g.eye.xyz;
    let far = length(way);
    let clear = exp(-far * g.eye.w);
    // Внизу между домами туман гуще.
    let low = 0.30 * exp(-max(world.y, 0.0) * g.eye.w * 90.0) * (1.0 - exp(-far * g.eye.w * 3.0));
    let left = clear * (1.0 - low);
    return vec4<f32>(mix(haze(way / far), color, left), left);
}

struct VSOut {
    @builtin(position) position: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) uv: vec2<f32>,                       // мировые единицы от края грани
    @location(2) @interpolate(flat) face: vec2<f32>,  // размер грани
    @location(3) @interpolate(flat) normal: vec3<f32>,
    @location(4) @interpolate(flat) color: vec4<f32>, // w: свежесть файла
    @location(5) @interpolate(flat) mark: f32,        // 1 под курсором, 2 выбрана
    @location(6) @interpolate(flat) seed: f32,
    @location(7) @interpolate(flat) window: f32,      // шаг окон
    @location(8) @interpolate(flat) slab: f32,
};

// Город растёт от середины к краям.
fn grown(center: vec2<f32>, seed: f32) -> f32 {
    let wait = min(length(center) / 1000.0, 0.7) * 0.75 + seed * 0.1;
    let t = clamp((g.forward.w * 1.6 - wait) / 0.95, 0.0, 1.0);
    let back = t - 1.0; // чуть выше нужного и обратно
    return max(1.0 + 2.2 * back * back * back + 1.2 * back * back, 0.0);
}

// С любой точки видно не больше трёх граней коробки: по одной на ось.
// Рисуем только их, 18 вершин вместо 36.
@vertex
fn vs_box(@builtin(vertex_index) vi: u32, @builtin(instance_index) ii: u32) -> VSOut {
    let id = visible[ii];
    let b = boxes[id];
    let seed = f32(b.look >> 8u) / 16777216.0;
    let slab = (b.look & 1u) != 0u;
    let height = b.height * select(grown(b.center, seed), 1.0, slab);
    let half_size = vec3<f32>(b.size.x, height, b.size.y) * 0.5;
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
        face = vec2<f32>(b.size.y, height);
    } else if (axis == 1u) {
        local = vec3<f32>(s.x, side.y, s.y);
        normal = vec3<f32>(0.0, side.y, 0.0);
        face = b.size;
    } else {
        local = vec3<f32>(s.x, s.y, side.z);
        normal = vec3<f32>(0.0, 0.0, side.z);
        face = vec2<f32>(b.size.x, height);
    }

    var out: VSOut;
    out.world = center + local * half_size;
    out.position = g.view_proj * vec4<f32>(out.world, 1.0);
    // Ещё не выросшие здания лежали бы прямо в плите и рябили.
    if (id == g.marks.z || height < b.height * 0.004) { out.position = vec4<f32>(2.0, 2.0, 2.0, 1.0); }
    out.uv = c * face;
    out.face = face;
    out.normal = normal;
    out.color = unpack4x8unorm(b.color);
    out.mark = select(select(0.0, 1.0, id == g.marks.x), 2.0, id == g.marks.y);
    out.seed = seed * 1000.0;
    let small = min(min(b.size.x, b.size.y), b.height);
    let large = max(max(b.size.x, b.size.y), b.height);
    out.window = max(small / 6.0, large / 26.0);
    out.slab = select(0.0, 1.0, slab);
    return out;
}

@fragment
fn fs_box(in: VSOut) -> @location(0) vec4<f32> {
    // Производные только здесь, до любых ветвлений.
    let aa = max(fwidth(in.uv), vec2<f32>(1e-5));
    let uv = clamp(in.uv, vec2<f32>(0.0), in.face); // на краю сглаживание заходит за грань
    let view = normalize(g.eye.xyz - in.world);
    let facing = clamp(dot(in.normal, view), 0.0, 1.0);
    let roof = step(0.5, in.normal.y);
    let fresh = in.color.w;
    let light = normalize(vec3<f32>(0.45, 0.8, 0.3));
    let diffuse = 0.42 + 0.58 * max(dot(in.normal, light), 0.0);

    let to_edge = min(uv, in.face - uv) / aa;
    let edge = min(to_edge.x, to_edge.y);
    // Вдали грань меньше пары пикселей: контур гасим, иначе он забьёт цвет.
    let sharp = smoothstep(3.0, 16.0, min(in.face.x / aa.x, in.face.y / aa.y));
    let line = (1.0 - smoothstep(0.6, 2.2, edge)) * sharp;

    var color: vec3<f32>;
    var glow: f32;
    if (in.slab > 0.5) {
        let tint = mix(vec3<f32>(0.35, 0.30, 0.95), vec3<f32>(0.15, 0.75, 0.95), fract(in.seed));
        let sheen = pow(1.0 - facing, 3.0) * 0.10;
        color = in.color.rgb * diffuse + hologram(facing * 0.9 + fract(in.seed)) * sheen;
        color += tint * line * 0.55;
        glow = line * 0.30;
    } else {
        let worn = 1.0 - smoothstep(0.06, 0.34, fresh);
        // Окна. Свежее здание светится почти целиком, заброшенное стоит тёмным.
        let count = max(round(in.face / in.window), vec2<f32>(1.0));
        let cell = in.face / count;
        let at = min(uv / cell, count - 0.001);
        let soft = aa / cell;
        let inside = abs(fract(at) - 0.5);
        let pane = (1.0 - smoothstep(vec2<f32>(0.29, 0.25) - soft * 0.5, vec2<f32>(0.29, 0.25) + soft * 0.5, inside));
        let seen = smoothstep(2.5, 7.0, min(1.0 / soft.x, 1.0 / soft.y));
        let share = mix(0.02, 0.80, fresh);
        let pick = hash3(vec3<f32>(floor(at), in.seed + in.normal.x * 3.0 + in.normal.z * 7.0));
        let lit = smoothstep(share + 0.02, share - 0.02, pick) * (0.55 + 0.45 * hash1(pick * 977.0));
        // Издали окна сливаются в ровный свет той же яркости.
        let windows = mix(share * 0.23, pane.x * pane.y * lit, seen) * (1.0 - roof);
        let dark_glass = pane.x * pane.y * seen * (1.0 - roof) * (1.0 - lit);

        let low = uv.y / max(in.face.y, 1e-5);
        color = in.color.rgb * diffuse * mix(mix(0.66, 0.40, seen * fresh) + 0.22 * low, 0.66, roof);
        color *= 1.0 - 0.45 * dark_glass;
        // Потёки и пятна на заброшенных.
        let dirt = noise2(uv / in.window * vec2<f32>(1.7, 0.45), in.seed) * 0.6 +
                   noise2(uv / in.window * 3.1, in.seed + 5.0) * 0.4;
        color *= 1.0 - worn * mix(0.25, 0.85 * smoothstep(0.35, 0.75, dirt), seen * 0.9);

        // Крыша: рамка внутри контура.
        let rim = min(in.face.x, in.face.y) * 0.13;
        let inset = min(min(uv.x, in.face.x - uv.x), min(uv.y, in.face.y - uv.y)) - rim;
        let frame = (1.0 - smoothstep(0.4, 1.6, abs(inset) / max(aa.x, aa.y))) * roof * sharp;

        // Голографический блик: скользит по граням, когда поворачивается камера.
        let phase = dot(view, vec3<f32>(1.3, 0.7, 0.9)) + in.seed * 0.01;
        let across = (uv.x + uv.y) / (in.face.x + in.face.y);
        let glare = pow(clamp(1.0 - abs(fract(phase * 1.5 - across * 0.6) - 0.5) * 3.2, 0.0, 1.0), 2.0);
        let film = hologram(facing * 1.4 + across * 0.5 + phase * 0.6);
        let shiny = mix(0.05, 1.0, fresh) * (1.0 - 0.8 * worn);
        color += film * shiny * (0.26 * glare + 0.40 * pow(1.0 - facing, 3.0) + 0.07 * roof);

        let neon = mix(in.color.rgb, vec3<f32>(1.0), 0.30);
        let bulb = mix(in.color.rgb * 1.15, vec3<f32>(1.0, 0.93, 0.80), 0.42);
        let trim = max(line, frame * 0.5) * (0.12 + 0.88 * fresh);
        color = mix(color, bulb, clamp(windows * 1.05, 0.0, 1.0));
        color = mix(color, neon, trim * 0.9);
        glow = max(windows * 0.55, trim * 0.85) * (0.15 + 0.85 * fresh) + 0.05 * fresh;
    }
    let marked = in.mark * (0.16 + line * 0.34);
    color = mix(color, vec3<f32>(0.75, 0.95, 1.0), clamp(marked, 0.0, 1.0));
    glow = max(glow, in.mark * (0.10 + 0.38 * line));
    let seen = fogged(clamp(color, vec3<f32>(0.0), vec3<f32>(1.0)), in.world);
    return vec4<f32>(seen.rgb + dither(in.position), clamp(glow * seen.w, 0.0, 1.0));
}

// ---- Небо и земля вокруг города ----

struct SkyOut {
    @builtin(position) position: vec4<f32>,
    @location(0) screen: vec2<f32>,
};
@vertex
fn vs_sky(@builtin(vertex_index) vi: u32) -> SkyOut {
    let p = vec2<f32>(f32((vi << 1u) & 2u), f32(vi & 2u)) * 2.0 - 1.0;
    return SkyOut(vec4<f32>(p, 1.0, 1.0), p);
}

fn stars(dir: vec3<f32>, scale: f32, amount: f32) -> f32 {
    let p = dir * scale;
    let i = floor(p);
    let h = hash3(i + 17.0);
    let spot = vec3<f32>(hash3(i + 3.0), hash3(i + 5.0), hash3(i + 9.0)) * 0.6 + 0.2;
    let near = length(fract(p) - spot);
    return step(1.0 - amount, h) * smoothstep(0.16, 0.0, near) * (0.4 + 0.6 * hash1(h * 311.0));
}

@fragment
fn fs_sky(in: SkyOut) -> @location(0) vec4<f32> {
    let dir = normalize(g.forward.xyz + g.right.xyz * in.screen.x * g.right.w + g.up.xyz * in.screen.y * g.up.w);
    // Земля: сетка неоновых линий, у города светлее.
    let reach = (g.eye.y - GROUND) / max(-dir.y, 1e-3);
    let spot = g.eye.xz + dir.xz * reach;
    let grid = spot / 100.0;
    let wide = max(fwidth(grid), vec2<f32>(1e-5));
    let near = abs(fract(grid - 0.5) - 0.5) / wide;
    let fade = 1.0 - smoothstep(0.04, 0.30, max(wide.x, wide.y));
    let lines = (1.0 - smoothstep(0.3, 1.7, min(near.x, near.y))) * fade;
    let air = haze(dir);

    if (dir.y < 0.0) {
        let away = length(max(abs(spot) - HALF_CITY, vec2<f32>(0.0)));
        let shine = exp(-away / 140.0);
        let tint = mix(vec3<f32>(0.75, 0.20, 0.95), vec3<f32>(0.15, 0.70, 1.0), 0.5 + 0.5 * sin(atan2(spot.y, spot.x)));
        var ground = vec3<f32>(0.018, 0.018, 0.050) + tint * shine * 0.20;
        ground += tint * lines * (0.10 + 0.55 * shine);
        let clear = exp(-reach * g.eye.w * 1.4);
        return vec4<f32>(mix(air, ground, clear) + dither(in.position), lines * shine * 0.4 * clear);
    }
    let rise = clamp(dir.y, 0.0, 1.0);
    var sky = mix(air, vec3<f32>(0.012, 0.012, 0.040), smoothstep(0.0, 0.55, rise));
    // Переливчатые ленты вроде полярного сияния.
    let turn = atan2(dir.x, dir.z);
    let wave = rise * 5.0 + 0.35 * sin(turn * 3.0) + 0.2 * sin(turn * 7.0 + 1.0);
    let ribbon = pow(0.5 + 0.5 * sin(wave * 3.0), 6.0) * smoothstep(0.02, 0.15, rise) * (1.0 - smoothstep(0.35, 0.7, rise));
    sky += hologram(turn * 0.35 + rise * 1.5) * ribbon * 0.075;
    let star = (stars(dir, 90.0, 0.10) + stars(dir, 170.0, 0.06) * 0.6) * smoothstep(0.03, 0.25, rise);
    sky += vec3<f32>(0.80, 0.88, 1.0) * star;
    return vec4<f32>(sky + dither(in.position), star * 0.5);
}

// ---- Разрушение здания ----

struct ChunkOut {
    @builtin(position) position: vec4<f32>,
    @location(0) world: vec3<f32>,
    @location(1) uv: vec2<f32>,
    @location(2) @interpolate(flat) normal: vec3<f32>,
    @location(3) @interpolate(flat) heat: f32,
};
fn turned(v: vec3<f32>, axis: vec3<f32>, angle: f32) -> vec3<f32> {
    let c = cos(angle);
    let s = sin(angle);
    return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
}
fn fall_size() -> f32 { return max(max(g.fall_plan.z, g.fall_plan.w), g.fall_side.y * 0.6); }

@vertex
fn vs_chunk(@builtin(vertex_index) vi: u32, @builtin(instance_index) ii: u32) -> ChunkOut {
    let n = vec3<u32>(g.fall_grid.xyz);
    let cell = vec3<f32>(f32(ii % n.x), f32(ii / (n.x * n.z)), f32(ii / n.x % n.z));
    let share = (cell + 0.5) / g.fall_grid.xyz;
    let size = vec3<f32>(g.fall_plan.z, g.fall_side.y, g.fall_plan.w);
    let r = vec4<f32>(hash3(cell + 1.0), hash3(cell + 21.0), hash3(cell + 43.0), hash3(cell + 67.0));

    // Полторы секунды на падение, дальше обломки тают. Нижние срываются первыми.
    let whole = fall_size();
    let time = g.fall_side.z * 2.0;
    let own = max(time - 0.10 - 0.22 * share.y - 0.10 * r.x, 0.0);
    let gravity = 6.0 * max(size.y, whole * 0.5);
    let start = share.y * size.y;
    let jump = whole * (0.2 + 0.7 * r.y);
    let half_size = size / g.fall_grid.xyz * 0.5;
    let rest = half_size.y;
    let landing = (jump + sqrt(jump * jump + 2.0 * gravity * max(start - rest, 0.0))) / gravity;
    let flying = min(own, landing);
    let push = normalize(share.xz - 0.5 + (r.zw - 0.5) * 0.5 + 1e-4);
    let slide = 1.0 - exp(-3.0 * flying);
    let place = vec3<f32>(
        (share.x - 0.5) * size.x + push.x * whole * (0.15 + 0.75 * r.z) * slide,
        max(start + jump * flying - 0.5 * gravity * flying * flying, rest),
        (share.z - 0.5) * size.z + push.y * whole * (0.15 + 0.75 * r.w) * slide);
    let melt = 1.0 - smoothstep(1.15, 1.75, time + r.x * 0.2);

    let axis_id = vi / 12u;
    let back = select(1.0, -1.0, vi % 12u >= 6u);
    var corners = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0),
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, 1.0), vec2<f32>(-1.0, 1.0));
    let s = corners[vi % 6u];
    var local = vec3<f32>(back, s.x, s.y);
    var normal = vec3<f32>(back, 0.0, 0.0);
    if (axis_id == 1u) { local = vec3<f32>(s.x, back, s.y); normal = vec3<f32>(0.0, back, 0.0); }
    if (axis_id == 2u) { local = vec3<f32>(s.x, s.y, back); normal = vec3<f32>(0.0, 0.0, back); }
    let axis = normalize(r.yzw - 0.5 + 1e-3);
    let angle = flying * (3.0 + 7.0 * r.x);

    var out: ChunkOut;
    out.world = vec3<f32>(g.fall_plan.x, g.fall_side.x, g.fall_plan.y) + place +
                turned(local * half_size * 0.96 * melt, axis, angle);
    out.position = g.view_proj * vec4<f32>(out.world, 1.0);
    out.uv = s;
    out.normal = turned(normal, axis, angle);
    // Вспышка в начале, потом разгораются тающие.
    out.heat = max(1.0 - time / 0.22, 0.0) + (1.0 - melt) * 0.9 + 0.12 * r.y;
    return out;
}

@fragment
fn fs_chunk(in: ChunkOut) -> @location(0) vec4<f32> {
    let aa = max(fwidth(in.uv), vec2<f32>(1e-5));
    let edge = min((1.0 - abs(in.uv.x)) / aa.x, (1.0 - abs(in.uv.y)) / aa.y);
    let line = 1.0 - smoothstep(0.6, 2.2, edge);
    let heat = clamp(in.heat, 0.0, 1.0);
    let diffuse = 0.4 + 0.6 * max(dot(in.normal, normalize(vec3<f32>(0.45, 0.8, 0.3))), 0.0);
    let neon = mix(g.fall_color.rgb, vec3<f32>(1.0), 0.35);
    var color = mix(g.fall_color.rgb * diffuse * 0.8, neon, max(line * 0.7, heat));
    let seen = fogged(color, in.world);
    return vec4<f32>(seen.rgb, clamp(max(heat, line * 0.5) * seen.w, 0.0, 1.0));
}

struct RingOut {
    @builtin(position) position: vec4<f32>,
    @location(0) at: vec2<f32>,
};
@vertex
fn vs_ring(@builtin(vertex_index) vi: u32) -> RingOut {
    var corners = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0),
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, 1.0), vec2<f32>(-1.0, 1.0));
    let c = corners[vi];
    let whole = fall_size();
    let world = vec3<f32>(g.fall_plan.x + c.x * whole * 2.6, g.fall_side.x + whole * 0.01,
                          g.fall_plan.y + c.y * whole * 2.6);
    return RingOut(g.view_proj * vec4<f32>(world, 1.0), c);
}
@fragment
fn fs_ring(in: RingOut) -> @location(0) vec4<f32> {
    let time = clamp(g.fall_side.z * 2.0 - 0.12, 0.0, 1.2) / 1.2;
    let radius = 0.95 * (1.0 - pow(1.0 - time, 3.0));
    let r = length(in.at);
    let wave = exp(-pow((r - radius) / 0.035, 2.0)) + 0.25 * exp(-pow((r - radius * 0.8) / 0.12, 2.0));
    let power = wave * (1.0 - time) * smoothstep(1.0, 0.9, r) * step(0.001, time);
    let color = mix(g.fall_color.rgb, hologram(r * 1.5), 0.45);
    return vec4<f32>(color * power * 0.8, power * 0.7);
}
)WGSL";

// Ореол: яркие места уменьшаются в несколько приёмов и складываются обратно.
inline constexpr const char* kGlowShader = R"WGSL(
@group(0) @binding(0) var smooth_sampler: sampler;
@group(0) @binding(1) var source: texture_2d<f32>;
@group(0) @binding(2) var halo: texture_2d<f32>;

struct VSOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};
@vertex
fn vs_full(@builtin(vertex_index) vi: u32) -> VSOut {
    let p = vec2<f32>(f32((vi << 1u) & 2u), f32(vi & 2u));
    return VSOut(vec4<f32>(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0), p);
}
fn at(uv: vec2<f32>) -> vec4<f32> { return textureSampleLevel(source, smooth_sampler, uv, 0.0); }
fn bright(uv: vec2<f32>) -> vec3<f32> {
    let c = at(uv);
    return c.rgb * c.a;
}

@fragment
fn fs_bright(in: VSOut) -> @location(0) vec4<f32> {
    let d = 1.0 / vec2<f32>(textureDimensions(source));
    let c = bright(in.uv) * 4.0 + bright(in.uv + d) + bright(in.uv - d) +
            bright(in.uv + vec2<f32>(d.x, -d.y)) + bright(in.uv + vec2<f32>(-d.x, d.y));
    return vec4<f32>(c / 8.0, 1.0);
}
@fragment
fn fs_down(in: VSOut) -> @location(0) vec4<f32> {
    let d = 1.0 / vec2<f32>(textureDimensions(source));
    let c = at(in.uv) * 4.0 + at(in.uv + d) + at(in.uv - d) +
            at(in.uv + vec2<f32>(d.x, -d.y)) + at(in.uv + vec2<f32>(-d.x, d.y));
    return vec4<f32>(c.rgb / 8.0, 1.0);
}
@fragment
fn fs_up(in: VSOut) -> @location(0) vec4<f32> {
    let d = 1.0 / vec2<f32>(textureDimensions(source));
    let x = vec2<f32>(d.x, 0.0);
    let y = vec2<f32>(0.0, d.y);
    let c = (at(in.uv + x) + at(in.uv - x) + at(in.uv + y) + at(in.uv - y)) * 2.0 +
            at(in.uv + x + y) + at(in.uv - x - y) + at(in.uv + x - y) + at(in.uv - x + y);
    return vec4<f32>(c.rgb / 12.0 * 0.85, 1.0);
}
@fragment
fn fs_final(in: VSOut) -> @location(0) vec4<f32> {
    let base = textureSampleLevel(source, smooth_sampler, in.uv, 0.0).rgb;
    let light = textureSampleLevel(halo, smooth_sampler, in.uv, 0.0).rgb * 0.8;
    var color = base + light * (1.0 - base); // не выгорает в белое
    let off = in.uv - 0.5;
    color *= 1.0 - 0.45 * dot(off, off);
    let noise = fract(52.9829189 * fract(dot(in.position.xy, vec2<f32>(0.06711056, 0.00583715)))) - 0.5;
    return vec4<f32>(color + noise / 255.0, 1.0);
}
)WGSL";

} // namespace diskcity::scene
