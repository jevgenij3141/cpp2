#ifdef VULKAN_BACKEND
layout(std140, set = 3, binding = 0) uniform Frame {
    vec4 camera;
    vec4 motion;
};
#else
uniform vec4 camera;
uniform vec4 motion;
#endif
layout(location = 0) out vec4 color;

#ifdef RIDGE_RUN
float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float noise(vec2 p) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(cell), hash(cell + vec2(1, 0)), f.x),
               mix(hash(cell + vec2(0, 1)), hash(cell + vec2(1)), f.x), f.y);
}

float terrain(vec2 p) {
    float verge = smoothstep(5.4, 30.0, abs(p.x));
    return verge * (3.0 + 27.0 * noise(p * 0.031) + 7.0 * noise(p * 0.085));
}

vec3 landscape(vec2 uv) {
    vec3 origin = vec3(motion.x, 1.75, motion.y - 2.0);
    vec3 ray = normalize(vec3(uv.x, uv.y - 0.16, 0.84));
    const vec3 sun = vec3(-0.63, 0.46, 0.624);
    float light = max(dot(ray, sun), 0.0);
    vec3 horizon = vec3(0.83, 0.72, 0.56);
    vec3 sky = mix(horizon, vec3(0.23, 0.48, 0.72), clamp(ray.y * 1.8, 0.0, 1.0));
    sky += vec3(1.0, 0.62, 0.23) * (0.38 * pow(light, 16.0) + 0.75 * pow(light, 420.0));
    vec2 cloud = ray.xz * (2.7 / max(ray.y, 0.07));
    sky = mix(sky, vec3(0.92, 0.86, 0.77),
        smoothstep(0.53, 0.84, noise(cloud + vec2(camera.z * 0.019, 0))) * smoothstep(0.05, 0.3, ray.y));

    float distance = 0.1;
    vec3 p = origin;
    vec3 scene = sky;
    for (int iteration = 0; iteration < 85; ++iteration) {
        p = origin + ray * distance;
        float gap = p.y - terrain(p.xz);
        if (gap < 0.065) {
            float road = 1.0 - smoothstep(4.88, 5.06, abs(p.x));
            float grit = noise(p.xz * 15.0);
            float stone = noise(p.xz * 0.65);
            vec3 soil = mix(vec3(0.21, 0.13, 0.076), vec3(0.56, 0.40, 0.22), stone);
            soil *= 0.87 + 0.25 * grit;
            vec2 d = vec2(0.20, 0);
            vec3 normal = normalize(vec3(terrain(p.xz - d) - terrain(p.xz + d), 0.4,
                                          terrain(p.xz - d.yx) - terrain(p.xz + d.yx)));
            soil *= 0.57 + 0.50 * max(0.0, dot(normal, sun));
            vec3 asphalt = vec3(0.13, 0.133, 0.139) * (0.82 + 0.3 * grit);
            float edge = 1.0 - smoothstep(0.055, 0.11, abs(abs(p.x) - 4.69));
            float center = (1.0 - smoothstep(0.045, 0.1, abs(p.x))) * step(0.51, fract(p.z * 0.115));
            asphalt = mix(asphalt, vec3(0.85, 0.76, 0.55), max(edge, center));
            scene = mix(mix(soil, asphalt, road), horizon, 1.0 - exp(-distance * 0.008));
            break;
        }
        distance += clamp(gap * 0.78, 0.16, 9.0);
        if (distance > 235.0) break;
    }
    float plane = (motion.w - origin.z) / ray.z;
    if (plane > 0.1 && plane < distance) {
        vec2 gate = (origin + ray * plane).xy;
        float x = abs(gate.x - motion.z);
        bool post = abs(x - 1.85) < 0.11 && gate.y > 0.0 && gate.y < 3.0;
        bool beam = abs(gate.y - 2.93) < 0.15 && x < 1.95;
        if (post || beam) {
            float stripe = step(0.5, fract((gate.y + x) * 3.8));
            scene = mix(vec3(0.04, 0.34, 0.46), vec3(0.52, 0.95, 0.98), stripe);
        }
    }
    vec2 screen = uv * camera.y / camera.xy;
    float hood = -0.422 + 0.078 * exp(-12.0 * screen.x * screen.x) - 0.055 * abs(screen.x);
    if (screen.y < hood) {
        float sheen = clamp(0.16 + 0.45 * sin(screen.x * 7.0) + 1.5 * (screen.y + 0.5), 0.0, 1.0);
        scene = mix(vec3(0.052, 0.09, 0.14), vec3(0.27, 0.37, 0.47), sheen);
        scene *= 0.87 + 0.13 * step(0.012, abs(screen.x));
    }
    return scene * (1.0 - 0.16 * dot(screen, screen));
}
#else
vec3 triangle(vec2 p) {
    float c = cos(camera.w), s = sin(camera.w);
    p = mat2(c, s, -s, c) * p;
    vec2 a = vec2(0, 0.35), b = vec2(-0.35, -0.26), d = vec2(0.35, -0.26);
    float v = (p.y - b.y) / (a.y - b.y);
    float w = (p.x - mix(b.x, a.x, v)) / (d.x - b.x);
    vec3 weights = vec3(v, 1.0 - v - w, w);
    float edge = min(weights.x, min(weights.y, weights.z));
    vec3 fill = weights.x * vec3(0.98, 0.34, 0.25) + weights.y * vec3(0.2, 0.85, 0.67)
                + weights.z * vec3(0.26, 0.54, 1.0);
    vec3 background = mix(vec3(0.026, 0.038, 0.068), vec3(0.08, 0.12, 0.20), exp(-3.0 * dot(p, p)));
    return mix(background, fill, smoothstep(-0.005, 0.005, edge));
}
#endif

void main() {
    vec2 pixel = gl_FragCoord.xy;
#ifdef VULKAN_BACKEND
    pixel.y = camera.y - pixel.y;
#endif
    vec2 uv = (pixel - 0.5 * camera.xy) / camera.y;
#ifdef RIDGE_RUN
    color = vec4(landscape(uv), 1);
#else
    color = vec4(triangle(uv), 1);
#endif
}
