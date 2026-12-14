#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef __CUDACC__
#define HD __host__ __device__
#else
#define HD
#endif

struct V3 { float x, y, z; };
HD inline V3 v3(float x, float y, float z) { V3 r; r.x = x; r.y = y; r.z = z; return r; }
HD inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
HD inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
HD inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
HD inline V3 operator*(float s, V3 a) { return a * s; }
HD inline V3 operator*(V3 a, V3 b) { return v3(a.x * b.x, a.y * b.y, a.z * b.z); }
HD inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
HD inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
HD inline float len(V3 a) { return sqrtf(dot(a, a)); }
HD inline V3 norm(V3 a) { float l = len(a); return l > 1e-20f ? a * (1.0f / l) : v3(0, 0, 1); }
HD inline float maxc(V3 a) { return fmaxf(a.x, fmaxf(a.y, a.z)); }
HD inline float clamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

struct RGBA { unsigned char r, g, b, a; };

static const int MAX_DEPTH = 16;        
static const int MAX_EXT_LIGHTS = 4;    
static const float EPS = 5e-4f;         
static const float IOR = 1.3f;          
static const float MIN_WEIGHT = 0.004f; 
static const float MIN_LIGHT = 0.0025f; 

struct Tri {
    V3 v0, e1, e2, n; 
    int body;
};

struct Body {
    V3 center;
    float bsR;          
    V3 color;
    float refl, transp;
    int triStart, triCount;
    int beadStart, beadCount;
    float beadR;
    int isFloor;
};

struct Bead  { V3 pos; V3 emit; };   
struct Light { V3 pos; V3 col; };    

struct Scene {
    const Tri* tris;     int nTris;
    const Body* bodies;  int nBodies;   
    const Bead* beads;
    const Light* lights; int nLights;
    const RGBA* tex;     int texW, texH;
    V3 fp0, fu, fv;                     
    float fuInv, fvInv;                
    V3 floorTint;
    int maxDepth;
};

struct Cam {
    V3 pos, fwd, right, up;
    float tx, ty;   
};

HD inline bool raySphereBound(V3 o, V3 d, V3 c, float r, float tmax) {
    V3 oc = o - c;
    float b = dot(oc, d);
    float cc = dot(oc, oc) - r * r;
    if (cc > 0.f && b > 0.f) return false;
    float disc = b * b - cc;
    if (disc < 0.f) return false;
    return (-b - sqrtf(disc)) < tmax;
}

HD inline bool rayTri(V3 o, V3 d, const Tri& T, float tmax, float& t) {
    V3 p = cross(d, T.e2);
    float det = dot(T.e1, p);
    if (fabsf(det) < 1e-9f) return false;
    float inv = 1.f / det;
    V3 s = o - T.v0;
    float u = dot(s, p) * inv;
    if (u < 0.f || u > 1.f) return false;
    V3 q = cross(s, T.e1);
    float v = dot(d, q) * inv;
    if (v < 0.f || u + v > 1.f) return false;
    float tt = dot(T.e2, q) * inv;
    if (tt <= EPS || tt >= tmax) return false;
    t = tt;
    return true;
}

HD inline bool rayBead(V3 o, V3 d, V3 c, float r, float tmax, float& t) {
    V3 oc = o - c;
    float b = dot(oc, d);
    float cc = dot(oc, oc) - r * r;
    float disc = b * b - cc;
    if (disc < 0.f) return false;
    float tt = -b - sqrtf(disc);
    if (tt <= 1e-4f || tt >= tmax) return false;
    t = tt;
    return true;
}

struct Hit {
    float t;
    int tri;   
    int bead;  
};

HD inline bool intersectScene(const Scene& S, V3 o, V3 d, Hit& h) {
    h.t = 1e30f; h.tri = -1; h.bead = -1;
    for (int b = 0; b < S.nBodies; ++b) {
        const Body& B = S.bodies[b];
        if (!raySphereBound(o, d, B.center, B.bsR, h.t)) continue;
        for (int i = 0; i < B.triCount; ++i) {
            float t;
            if (rayTri(o, d, S.tris[B.triStart + i], h.t, t)) { h.t = t; h.tri = B.triStart + i; h.bead = -1; }
        }
        for (int i = 0; i < B.beadCount; ++i) {
            float t;
            if (rayBead(o, d, S.beads[B.beadStart + i].pos, B.beadR, h.t, t)) { h.t = t; h.bead = B.beadStart + i; h.tri = -1; }
        }
    }
    return h.tri >= 0 || h.bead >= 0;
}

HD inline float shadowTransmittance(const Scene& S, V3 o, V3 d, float tmax, unsigned long long& rays) {
    ++rays;
    float T = 1.f;
    for (int b = 0; b < S.nBodies; ++b) {
        const Body& B = S.bodies[b];
        if (!raySphereBound(o, d, B.center, B.bsR, tmax)) continue;
        float k = B.isFloor ? 0.f : B.transp;
        for (int i = 0; i < B.triCount; ++i) {
            float t;
            if (rayTri(o, d, S.tris[B.triStart + i], tmax, t)) {
                T *= k;
                if (T < 0.02f) return 0.f;
            }
        }
    }
    return T;
}

HD inline V3 texel(const Scene& S, int x, int y) {
    RGBA c = S.tex[y * S.texW + x];
    return v3(c.r * (1.f / 255.f), c.g * (1.f / 255.f), c.b * (1.f / 255.f));
}

HD inline V3 sampleFloor(const Scene& S, V3 p) {
    V3 r = p - S.fp0;
    float u = clamp01(dot(r, S.fu) * S.fuInv);
    float v = clamp01(dot(r, S.fv) * S.fvInv);
    float fx = u * (S.texW - 1), fy = v * (S.texH - 1);
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = x0 + 1 < S.texW ? x0 + 1 : x0, y1 = y0 + 1 < S.texH ? y0 + 1 : y0;
    float ax = fx - x0, ay = fy - y0;
    V3 c = texel(S, x0, y0) * ((1 - ax) * (1 - ay)) + texel(S, x1, y0) * (ax * (1 - ay)) +
           texel(S, x0, y1) * ((1 - ax) * ay) + texel(S, x1, y1) * (ax * ay);
    return c * S.floorTint;
}

HD inline V3 backgroundColor(V3) { return v3(0.f, 0.f, 0.f); }

struct Item { V3 o, d, w; int depth; };

HD inline V3 tracePath(const Scene& S, V3 o0, V3 d0, unsigned long long& rays) {
    Item st[2 * MAX_DEPTH + 4];
    int sp = 0;
    st[sp].o = o0; st[sp].d = d0; st[sp].w = v3(1, 1, 1); st[sp].depth = 0; ++sp;
    V3 acc = v3(0, 0, 0);

    while (sp > 0) {
        Item it = st[--sp];
        ++rays;
        Hit h;
        if (!intersectScene(S, it.o, it.d, h)) { acc = acc + it.w * backgroundColor(it.d); continue; }
        if (h.bead >= 0) { acc = acc + it.w * S.beads[h.bead].emit; continue; }

        const Tri& T = S.tris[h.tri];
        const Body& B = S.bodies[T.body];
        V3 P = it.o + it.d * h.t;
        float facing = dot(it.d, T.n);
        bool inside = facing > 0.f;             
        V3 n = inside ? T.n * -1.f : T.n;       

        V3 base = B.isFloor ? sampleFloor(S, P) : B.color;
        float kr = B.refl, kt = B.transp;
        float ksum = kr + kt;
        if (ksum > 1.f) { kr /= ksum; kt /= ksum; }
        float kl = 1.f - kr - kt;

        V3 shaded = base * 0.04f;
        V3 view = it.d * -1.f;
        V3 Po = P + n * EPS;
        for (int li = 0; li < S.nLights; ++li) {
            V3 Lp = S.lights[li].pos;
            V3 dir = Lp - P;
            float dist2 = dot(dir, dir);
            float dist = sqrtf(dist2);
            V3 l = dir * (1.f / dist);
            float ndl = dot(n, l);
            if (ndl <= 0.f) continue;
            float att = 1.f / (1.f + 0.05f * dist + 0.02f * dist2);
            V3 lc = S.lights[li].col;
            if (maxc(lc) * att * ndl < MIN_LIGHT) continue;
            float sh = shadowTransmittance(S, Po, l, dist - 2.f * EPS, rays);
            if (sh <= 0.f) continue;
            V3 r = n * (2.f * ndl) - l;
            float sp_ = powf(fmaxf(dot(r, view), 0.f), 40.f) * (B.isFloor ? 0.25f : 0.6f);
            shaded = shaded + (base * ndl + v3(sp_, sp_, sp_)) * lc * (att * sh);
        }
        acc = acc + it.w * shaded * kl;

        if (it.depth >= S.maxDepth) continue;

        if (kr * maxc(it.w) > MIN_WEIGHT) {
            V3 r = it.d - n * (2.f * dot(it.d, n));
            Item& c = st[sp++];
            c.o = Po; c.d = norm(r); c.w = it.w * kr; c.depth = it.depth + 1;
        }
        if (kt * maxc(it.w) > MIN_WEIGHT && !B.isFloor) {
            float eta = inside ? IOR : 1.f / IOR;
            float cosi = -dot(it.d, n);
            float k = 1.f - eta * eta * (1.f - cosi * cosi);
            Item& c = st[sp++];
            c.depth = it.depth + 1;
            if (k < 0.f) { 
                V3 r = it.d - n * (2.f * dot(it.d, n));
                c.o = Po; c.d = norm(r); c.w = it.w * kt;
            } else {
                V3 t = it.d * eta + n * (eta * cosi - sqrtf(k));
                c.o = P - n * EPS; c.d = norm(t);
                c.w = it.w * kt * (v3(1, 1, 1) * 0.35f + B.color * 0.65f); 
            }
        }
    }
    return acc;
}

HD inline unsigned char toByte(float c) {
    c = 1.f - expf(-1.4f * c);          
    c = powf(c, 1.f / 1.6f);
    return (unsigned char)(clamp01(c) * 255.f + 0.5f);
}

HD inline RGBA renderPixel(const Scene& S, const Cam& cam, int x, int y, int W, int H, int ssaa,
                           unsigned long long& rays) {
    V3 sum = v3(0, 0, 0);
    float inv = 1.f / ssaa;
    for (int sy = 0; sy < ssaa; ++sy)
        for (int sx = 0; sx < ssaa; ++sx) {
            float px = x + (sx + 0.5f) * inv, py = y + (sy + 0.5f) * inv;
            float u = (2.f * px / W - 1.f) * cam.tx;
            float v = (1.f - 2.f * py / H) * cam.ty;
            V3 d = norm(cam.fwd + cam.right * u + cam.up * v);
            sum = sum + tracePath(S, cam.pos, d, rays);
        }
    sum = sum * (inv * inv);
    RGBA o; o.r = toByte(sum.x); o.g = toByte(sum.y); o.b = toByte(sum.z); o.a = 255;
    return o;
}

#ifdef __CUDACC__
static const int BX = 16, BY = 16;

__global__ void renderKernel(Scene S, Cam cam, int W, int H, int ssaa, RGBA* out, unsigned long long* counter) {
    __shared__ unsigned long long blockRays;
    int tid = threadIdx.y * blockDim.x + threadIdx.x;
    if (tid == 0) blockRays = 0ULL;
    __syncthreads();
    unsigned long long rays = 0ULL;
    int x = blockIdx.x * blockDim.x + threadIdx.x;
    int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x < W && y < H) out[y * W + x] = renderPixel(S, cam, x, y, W, H, ssaa, rays);
    atomicAdd(&blockRays, rays);
    __syncthreads();
    if (tid == 0) atomicAdd(counter, blockRays);
}
#endif

struct MotionParams { double r0, z0, phi0, Ar, Az, wr, wz, wphi, pr, pz; };
struct BodyIn { double c[3], col[3], R, refl, transp; int nEdge; };
struct Input {
    int frames = 0;
    std::string pattern;
    int W = 0, H = 0;
    double fov = 90;
    MotionParams cam{}, tgt{};
    BodyIn body[3]{};
    double fl[4][3]{};
    std::string tex;
    double tint[3]{}, floorRefl = 0;
    int nExt = 0;
    double extPos[MAX_EXT_LIGHTS][3]{}, extCol[MAX_EXT_LIGHTS][3]{};
    int depth = 0, ssaa = 1;
};

static bool readMotion(MotionParams& m) {
    return (bool)(std::cin >> m.r0 >> m.z0 >> m.phi0 >> m.Ar >> m.Az >> m.wr >> m.wz >> m.wphi >> m.pr >> m.pz);
}

static bool readInput(Input& in) {
    if (!(std::cin >> in.frames >> in.pattern >> in.W >> in.H >> in.fov)) return false;
    if (!readMotion(in.cam) || !readMotion(in.tgt)) return false;
    for (int i = 0; i < 3; ++i) {
        BodyIn& b = in.body[i];
        if (!(std::cin >> b.c[0] >> b.c[1] >> b.c[2] >> b.col[0] >> b.col[1] >> b.col[2] >> b.R >> b.refl >> b.transp >> b.nEdge))
            return false;
    }
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 3; ++k)
            if (!(std::cin >> in.fl[i][k])) return false;
    if (!(std::cin >> in.tex >> in.tint[0] >> in.tint[1] >> in.tint[2] >> in.floorRefl)) return false;
    int n;
    if (!(std::cin >> n)) return false;
    in.nExt = std::min(n, MAX_EXT_LIGHTS);
    if (n > MAX_EXT_LIGHTS) fprintf(stderr, "Предупреждение: источников больше %d, лишние игнорируются\n", MAX_EXT_LIGHTS);
    for (int i = 0; i < n; ++i) {
        double p[3], c[3];
        if (!(std::cin >> p[0] >> p[1] >> p[2] >> c[0] >> c[1] >> c[2])) return false;
        if (i < MAX_EXT_LIGHTS) for (int k = 0; k < 3; ++k) { in.extPos[i][k] = p[k]; in.extCol[i][k] = c[k]; }
    }
    if (!(std::cin >> in.depth >> in.ssaa)) return false;
    return true;
}

static std::string expandPath(const std::string& p) {
    if (!p.empty() && p[0] == '~') {
        const char* h = getenv("HOME");
        if (h) return std::string(h) + p.substr(1);
    }
    return p;
}

static bool validate(Input& in) {
    bool ok = true;
    auto bad = [&](const char* m) { fprintf(stderr, "Ошибка входных данных: %s\n", m); ok = false; };
    if (in.frames <= 0) bad("число кадров должно быть положительным");
    if (in.W <= 0 || in.H <= 0 || (long long)in.W * in.H > 100000000LL) bad("недопустимое разрешение");
    if (!(in.fov > 1 && in.fov < 179)) bad("угол обзора должен быть в диапазоне (1, 179) градусов");
    {
        int nd = 0; bool other = false;
        for (size_t i = 0; i < in.pattern.size(); ++i)
            if (in.pattern[i] == '%') {
                char c = i + 1 < in.pattern.size() ? in.pattern[i + 1] : '\0';
                if (c == 'd') ++nd; else if (c != '%') other = true;
                ++i;
            }
        if (nd != 1 || other) bad("путь к кадрам должен содержать ровно один спецификатор %d");
    }
    if (in.ssaa < 1) bad("корень числа лучей на пиксель должен быть >= 1");
    if (in.depth < 0) bad("глубина рекурсии не может быть отрицательной");
    for (int i = 0; i < 3; ++i) {
        if (in.body[i].R <= 0) bad("радиус тела должен быть положительным");
        if (in.body[i].nEdge < 0) bad("число источников на ребре не может быть отрицательным");
        if (in.body[i].refl < 0 || in.body[i].transp < 0) bad("коэффициенты отражения и прозрачности должны быть >= 0");
    }
    if (in.depth > MAX_DEPTH) { fprintf(stderr, "Предупреждение: глубина ограничена %d\n", MAX_DEPTH); in.depth = MAX_DEPTH; }
    return ok;
}

static bool endsWith(const std::string& s, const char* e) {
    size_t n = strlen(e);
    return s.size() >= n && std::equal(s.end() - n, s.end(), e, [](char a, char b) { return tolower(a) == tolower(b); });
}

static bool writeImage(const std::string& path, int w, int h, const std::vector<RGBA>& px) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    if (endsWith(path, ".ppm")) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        std::vector<unsigned char> rgb((size_t)w * h * 3);
        for (size_t i = 0; i < (size_t)w * h; ++i) { rgb[3 * i] = px[i].r; rgb[3 * i + 1] = px[i].g; rgb[3 * i + 2] = px[i].b; }
        ok = fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
    } else {
        int32_t hdr[2] = {w, h};
        ok = fwrite(hdr, sizeof(int32_t), 2, f) == 2 && fwrite(px.data(), sizeof(RGBA), px.size(), f) == px.size();
    }
    fclose(f);
    return ok;
}

static bool readPpmToken(FILE* f, int& v) {
    int c;
    do {
        c = fgetc(f);
        if (c == '#') while (c != '\n' && c != EOF) c = fgetc(f);
    } while (c != EOF && isspace(c));
    if (c == EOF) return false;
    v = 0;
    while (c != EOF && isdigit(c)) { v = v * 10 + (c - '0'); c = fgetc(f); }
    return true;
}

static bool readImage(const std::string& path, int& w, int& h, std::vector<RGBA>& px) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    if (endsWith(path, ".ppm")) {
        char m[3] = {0};
        int mx;
        if (fread(m, 1, 2, f) == 2 && m[0] == 'P' && m[1] == '6' && readPpmToken(f, w) && readPpmToken(f, h) && readPpmToken(f, mx) && w > 0 && h > 0) {
            std::vector<unsigned char> rgb((size_t)w * h * 3);
            if (fread(rgb.data(), 1, rgb.size(), f) == rgb.size()) {
                px.resize((size_t)w * h);
                for (size_t i = 0; i < px.size(); ++i) { px[i].r = rgb[3 * i]; px[i].g = rgb[3 * i + 1]; px[i].b = rgb[3 * i + 2]; px[i].a = 255; }
                ok = true;
            }
        }
    } else {
        int32_t hdr[2];
        if (fread(hdr, sizeof(int32_t), 2, f) == 2 && hdr[0] > 0 && hdr[1] > 0 && (long long)hdr[0] * hdr[1] < 100000000LL) {
            w = hdr[0]; h = hdr[1];
            px.resize((size_t)w * h);
            ok = fread(px.data(), sizeof(RGBA), px.size(), f) == px.size();
        }
    }
    fclose(f);
    return ok;
}

static void proceduralFloor(int& w, int& h, std::vector<RGBA>& px) {
    w = h = 256;
    px.resize((size_t)w * h);
    const int plank = 32, width = 8;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int bx = x / plank, by = y / plank;
            int lx = x % plank, ly = y % plank;
            bool horiz = ((bx + by) & 1) == 0;
            int a = horiz ? lx : ly, b = horiz ? ly : lx;
            int row = b / width, col = (a + row * width) / plank;
            unsigned hsh = (unsigned)(bx * 73856093u ^ by * 19349663u ^ row * 83492791u ^ col * 2654435761u);
            float shade = 0.35f + 0.25f * ((hsh >> 8) & 255) / 255.f;
            bool seam = (b % width == 0) || ((a + row * width) % plank == 0);
            if (seam) shade *= 0.35f;
            px[(size_t)y * w + x] = RGBA{(unsigned char)(shade * 150), (unsigned char)(shade * 118), (unsigned char)(shade * 95), 255};
        }
}

struct D3 { double x, y, z; };
static D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static double dotd(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static D3 crossd(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct Mesh {
    std::vector<D3> v;                       
    std::vector<std::vector<int>> faces;    
    std::vector<D3> faceN;                   
    std::set<std::pair<int, int>> edges;    
};

static Mesh buildMesh(std::vector<D3> verts) {
    Mesh m;
    double R = std::sqrt(dotd(verts[0], verts[0]));
    for (auto& p : verts) m.v.push_back({p.x / R, p.y / R, p.z / R});
    int n = (int)m.v.size();
    struct Plane { D3 nrm; double d; };
    std::vector<Plane> planes;
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            for (int k = j + 1; k < n; ++k) {
                D3 nr = crossd(m.v[j] - m.v[i], m.v[k] - m.v[i]);
                double l = std::sqrt(dotd(nr, nr));
                if (l < 1e-9) continue;
                nr = {nr.x / l, nr.y / l, nr.z / l};
                double d = dotd(nr, m.v[i]);
                bool pos = false, neg = false;
                for (int q = 0; q < n && !(pos && neg); ++q) {
                    double s = dotd(nr, m.v[q]) - d;
                    if (s > 1e-6) pos = true;
                    if (s < -1e-6) neg = true;
                }
                if (pos && neg) continue;
                if (d < 0) { nr = {-nr.x, -nr.y, -nr.z}; d = -d; }
                bool dup = false;
                for (auto& p : planes) if (dotd(p.nrm, nr) > 0.99999 && std::fabs(p.d - d) < 1e-6) { dup = true; break; }
                if (dup) continue;
                planes.push_back({nr, d});
            }
    for (auto& p : planes) {
        std::vector<int> idx;
        for (int q = 0; q < n; ++q) if (std::fabs(dotd(p.nrm, m.v[q]) - p.d) < 1e-6) idx.push_back(q);
        D3 c{0, 0, 0};
        for (int q : idx) { c.x += m.v[q].x; c.y += m.v[q].y; c.z += m.v[q].z; }
        c = {c.x / idx.size(), c.y / idx.size(), c.z / idx.size()};
        D3 ax = m.v[idx[0]] - c;
        D3 ay = crossd(p.nrm, ax);
        std::sort(idx.begin(), idx.end(), [&](int a, int b) {
            D3 da = m.v[a] - c, db = m.v[b] - c;
            return std::atan2(dotd(da, ay), dotd(da, ax)) < std::atan2(dotd(db, ay), dotd(db, ax));
        });
        for (size_t q = 0; q < idx.size(); ++q) {
            int a = idx[q], b = idx[(q + 1) % idx.size()];
            m.edges.insert({std::min(a, b), std::max(a, b)});
        }
        m.faces.push_back(idx);
        m.faceN.push_back(p.nrm);
    }
    return m;
}

static Mesh makeTetrahedron() { return buildMesh({{1, 1, 1}, {1, -1, -1}, {-1, 1, -1}, {-1, -1, 1}}); }
static Mesh makeHexahedron() {
    std::vector<D3> v;
    for (int x = -1; x <= 1; x += 2) for (int y = -1; y <= 1; y += 2) for (int z = -1; z <= 1; z += 2) v.push_back({(double)x, (double)y, (double)z});
    return buildMesh(v);
}
static Mesh makeDodecahedron() {
    const double f = (1.0 + std::sqrt(5.0)) / 2.0, g = 1.0 / f;
    std::vector<D3> v;
    for (int x = -1; x <= 1; x += 2) for (int y = -1; y <= 1; y += 2) for (int z = -1; z <= 1; z += 2) v.push_back({(double)x, (double)y, (double)z});
    for (int a = -1; a <= 1; a += 2)
        for (int b = -1; b <= 1; b += 2) {
            v.push_back({0, a * g, b * f});
            v.push_back({a * g, b * f, 0});
            v.push_back({a * f, 0, b * g});
        }
    return buildMesh(v);
}

struct HostScene {
    std::vector<Tri> tris;
    std::vector<Body> bodies;
    std::vector<Bead> beads;
    std::vector<Light> lights;
    std::vector<RGBA> tex;
    int texW = 0, texH = 0;
    V3 fp0, fu, fv;
    float fuInv, fvInv;
    V3 tint;
    int maxDepth = 0;
    int meshTris[3] = {0, 0, 0}, meshEdges[3] = {0, 0, 0}, meshFaces[3] = {0, 0, 0};
};

static V3 toV(const double* a) { return v3((float)a[0], (float)a[1], (float)a[2]); }

static bool buildScene(const Input& in, HostScene& hs) {
    Mesh meshes[3] = {makeTetrahedron(), makeHexahedron(), makeDodecahedron()}; // порядок как в варианте 2
    for (int i = 0; i < in.nExt; ++i) hs.lights.push_back({toV(in.extPos[i]), toV(in.extCol[i])});

    for (int b = 0; b < 3; ++b) {
        const BodyIn& bi = in.body[b];
        const Mesh& m = meshes[b];
        Body B{};
        D3 c{bi.c[0], bi.c[1], bi.c[2]};
        B.center = v3((float)c.x, (float)c.y, (float)c.z);
        B.color = toV(bi.col);
        B.refl = (float)bi.refl; B.transp = (float)bi.transp;
        B.beadR = (float)(0.05 * bi.R);
        B.bsR = (float)(bi.R * 1.01 + B.beadR);
        B.isFloor = 0;
        B.triStart = (int)hs.tris.size();
        for (size_t f = 0; f < m.faces.size(); ++f) {
            const auto& idx = m.faces[f];
            V3 nf = v3((float)m.faceN[f].x, (float)m.faceN[f].y, (float)m.faceN[f].z);
            auto P = [&](int q) { return v3((float)(c.x + bi.R * m.v[q].x), (float)(c.y + bi.R * m.v[q].y), (float)(c.z + bi.R * m.v[q].z)); };
            for (size_t q = 1; q + 1 < idx.size(); ++q) {
                Tri t; t.v0 = P(idx[0]); t.e1 = P(idx[q]) - t.v0; t.e2 = P(idx[q + 1]) - t.v0; t.n = nf; t.body = b;
                hs.tris.push_back(t);
            }
        }
        B.triCount = (int)hs.tris.size() - B.triStart;
        B.beadStart = (int)hs.beads.size();
        if (bi.nEdge > 0) {
            V3 lc = B.color * 0.6f + v3(0.4f, 0.4f, 0.4f);
            float inten = 1.0f / std::sqrt((float)bi.nEdge);
            for (auto& e : m.edges)
                for (int k = 1; k <= bi.nEdge; ++k) {
                    double s = (double)k / (bi.nEdge + 1);
                    D3 a = m.v[e.first], d = m.v[e.second];
                    V3 pos = v3((float)(c.x + bi.R * (a.x + (d.x - a.x) * s)), (float)(c.y + bi.R * (a.y + (d.y - a.y) * s)),
                                (float)(c.z + bi.R * (a.z + (d.z - a.z) * s)));
                    hs.beads.push_back({pos, lc * 3.0f});
                    hs.lights.push_back({pos, lc * (0.25f * inten)});
                }
        }
        B.beadCount = (int)hs.beads.size() - B.beadStart;
        hs.bodies.push_back(B);
        hs.meshTris[b] = B.triCount; hs.meshEdges[b] = (int)m.edges.size(); hs.meshFaces[b] = (int)m.faces.size();
    }

    V3 p0 = toV(in.fl[0]), p1 = toV(in.fl[1]), p2 = toV(in.fl[2]), p3 = toV(in.fl[3]);
    hs.fp0 = p0; hs.fu = p1 - p0; hs.fv = p3 - p0;
    hs.fuInv = 1.f / std::max(dot(hs.fu, hs.fu), 1e-12f);
    hs.fvInv = 1.f / std::max(dot(hs.fv, hs.fv), 1e-12f);
    Body F{};
    F.isFloor = 1; F.refl = (float)in.floorRefl; F.transp = 0; F.color = v3(1, 1, 1);
    F.triStart = (int)hs.tris.size(); F.triCount = 2; F.beadStart = 0; F.beadCount = 0; F.beadR = 0;
    F.center = (p0 + p1 + p2 + p3) * 0.25f;
    float r = 0;
    for (V3 p : {p0, p1, p2, p3}) r = std::max(r, len(p - F.center));
    F.bsR = r * 1.01f;
    V3 nf = norm(cross(p1 - p0, p3 - p0));
    if (nf.z < 0) nf = nf * -1.f;
    Tri t1; t1.v0 = p0; t1.e1 = p1 - p0; t1.e2 = p2 - p0; t1.n = nf; t1.body = 3;
    Tri t2; t2.v0 = p0; t2.e1 = p2 - p0; t2.e2 = p3 - p0; t2.n = nf; t2.body = 3;
    hs.tris.push_back(t1); hs.tris.push_back(t2);
    hs.bodies.push_back(F);

    std::string tp = expandPath(in.tex);
    if (!readImage(tp, hs.texW, hs.texH, hs.tex)) {
        fprintf(stderr, "Предупреждение: текстура '%s' не загружена, используется встроенный паркет\n", tp.c_str());
        proceduralFloor(hs.texW, hs.texH, hs.tex);
    }
    hs.tint = toV(in.tint);
    hs.maxDepth = in.depth;
    return true;
}

static Scene makeScene(const HostScene& hs) {
    Scene S{};
    S.tris = hs.tris.data(); S.nTris = (int)hs.tris.size();
    S.bodies = hs.bodies.data(); S.nBodies = (int)hs.bodies.size();
    S.beads = hs.beads.data();
    S.lights = hs.lights.data(); S.nLights = (int)hs.lights.size();
    S.tex = hs.tex.data(); S.texW = hs.texW; S.texH = hs.texH;
    S.fp0 = hs.fp0; S.fu = hs.fu; S.fv = hs.fv; S.fuInv = hs.fuInv; S.fvInv = hs.fvInv;
    S.floorTint = hs.tint; S.maxDepth = hs.maxDepth;
    return S;
}

static D3 motion(const MotionParams& m, double t) {
    double r = m.r0 + m.Ar * std::sin(m.wr * t + m.pr);
    double z = m.z0 + m.Az * std::sin(m.wz * t + m.pz);
    double p = m.phi0 + m.wphi * t;
    return {r * std::cos(p), r * std::sin(p), z};
}

static Cam makeCam(const Input& in, int frame) {
    double t = 2.0 * M_PI * frame / in.frames;
    D3 c = motion(in.cam, t), n = motion(in.tgt, t);
    V3 pos = v3((float)c.x, (float)c.y, (float)c.z);
    V3 fwd = norm(v3((float)n.x, (float)n.y, (float)n.z) - pos);
    V3 up0 = v3(0, 0, 1);
    V3 right = cross(fwd, up0);
    if (len(right) < 1e-6f) right = v3(1, 0, 0);
    right = norm(right);
    Cam cam;
    cam.pos = pos; cam.fwd = fwd; cam.right = right; cam.up = cross(right, fwd);
    cam.tx = (float)std::tan(in.fov * M_PI / 360.0);
    cam.ty = cam.tx * in.H / in.W;
    return cam;
}

static void printDefault() {
    printf("120\n");
    printf("frames/img_%%d.data\n");
    printf("640 480 90\n");
    printf("5.0 2.4 0.0   0.5 0.4   1.0 2.0 1.0   0.0 0.0\n");
    printf("0.0 0.0 0.1   0.3 0.2   1.0 3.0 1.0   0.0 1.0\n");
    printf("0.0 1.9 0.2    0.95 0.25 0.70   1.1 0.30 0.60   4\n");
    printf("-1.7 -1.0 0.2  0.20 0.40 1.00   1.0 0.45 0.50   3\n");
    printf("1.7 -1.0 0.2   0.25 0.95 0.55   1.1 0.35 0.55   2\n");
    printf("-6.0 -6.0 -1.0  -6.0 6.0 -1.0  6.0 6.0 -1.0  6.0 -6.0 -1.0  floor.data  0.5 0.46 0.42  0.3\n");
    printf("3\n");
    printf("-5.0 -4.0 7.0  0.55 0.5 0.45\n");
    printf("5.0 -3.0 5.0  0.15 0.22 0.5\n");
    printf("0.0 5.0 6.0  0.4 0.25 0.2\n");
    printf("8 2\n");
}

#ifdef __CUDACC__
#define CK(call) do { cudaError_t e_ = (call); if (e_ != cudaSuccess) { \
    fprintf(stderr, "CUDA error: %s (%s:%d)\n", cudaGetErrorString(e_), __FILE__, __LINE__); return false; } } while (0)

struct GpuState {
    Tri* tris = nullptr; Body* bodies = nullptr; Bead* beads = nullptr; Light* lights = nullptr; RGBA* tex = nullptr;
    RGBA* out = nullptr; unsigned long long* counter = nullptr;
    Scene scene{};
    cudaEvent_t e0{}, e1{};
};

template <class T>
static bool upload(T*& dst, const std::vector<T>& src) {
    size_t n = std::max<size_t>(src.size(), 1) * sizeof(T);
    CK(cudaMalloc(&dst, n));
    if (!src.empty()) CK(cudaMemcpy(dst, src.data(), src.size() * sizeof(T), cudaMemcpyHostToDevice));
    return true;
}

static bool gpuInit(GpuState& g, const HostScene& hs, int W, int H) {
    int cnt = 0;
    if (cudaGetDeviceCount(&cnt) != cudaSuccess || cnt == 0) { fprintf(stderr, "CUDA-устройство не найдено\n"); return false; }
    CK(cudaSetDevice(0));
    cudaDeviceProp p;
    CK(cudaGetDeviceProperties(&p, 0));
    fprintf(stderr, "GPU: %s (sm_%d%d), SM: %d\n", p.name, p.major, p.minor, p.multiProcessorCount);
    CK(cudaFree(0));
    if (!upload(g.tris, hs.tris) || !upload(g.bodies, hs.bodies) || !upload(g.beads, hs.beads) || !upload(g.lights, hs.lights) || !upload(g.tex, hs.tex)) return false;
    CK(cudaMalloc(&g.out, (size_t)W * H * sizeof(RGBA)));
    CK(cudaMalloc(&g.counter, sizeof(unsigned long long)));
    g.scene = makeScene(hs);
    g.scene.tris = g.tris; g.scene.bodies = g.bodies; g.scene.beads = g.beads; g.scene.lights = g.lights; g.scene.tex = g.tex;
    CK(cudaEventCreate(&g.e0));
    CK(cudaEventCreate(&g.e1));
    Cam c{};
    renderKernel<<<1, 1>>>(g.scene, c, 0, 0, 1, g.out, g.counter);
    CK(cudaGetLastError());
    CK(cudaDeviceSynchronize());
    return true;
}

static bool gpuFrame(GpuState& g, const Cam& cam, int W, int H, int ssaa, std::vector<RGBA>& host, double& ms, unsigned long long& rays) {
    CK(cudaEventRecord(g.e0));
    CK(cudaMemset(g.counter, 0, sizeof(unsigned long long)));
    dim3 block(BX, BY), grid((W + BX - 1) / BX, (H + BY - 1) / BY);
    renderKernel<<<grid, block>>>(g.scene, cam, W, H, ssaa, g.out, g.counter);
    CK(cudaGetLastError());
    CK(cudaMemcpy(host.data(), g.out, (size_t)W * H * sizeof(RGBA), cudaMemcpyDeviceToHost));
    CK(cudaMemcpy(&rays, g.counter, sizeof(rays), cudaMemcpyDeviceToHost));
    CK(cudaEventRecord(g.e1));
    CK(cudaEventSynchronize(g.e1));
    float f = 0;
    CK(cudaEventElapsedTime(&f, g.e0, g.e1));
    ms = f;
    return true;
}

static void gpuFree(GpuState& g) {
    cudaFree(g.tris); cudaFree(g.bodies); cudaFree(g.beads); cudaFree(g.lights); cudaFree(g.tex);
    cudaFree(g.out); cudaFree(g.counter);
    cudaEventDestroy(g.e0); cudaEventDestroy(g.e1);
}
#endif

static void cpuFrame(const Scene& S, const Cam& cam, int W, int H, int ssaa, std::vector<RGBA>& out, double& ms, unsigned long long& rays) {
    auto t0 = std::chrono::steady_clock::now();
    rays = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) out[(size_t)y * W + x] = renderPixel(S, cam, x, y, W, H, ssaa, rays);
    auto t1 = std::chrono::steady_clock::now();
    ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

int main(int argc, char** argv) {
    bool useGpu = true;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--cpu") useGpu = false;
        else if (a == "--gpu") useGpu = true;
        else if (a == "--default") { printDefault(); return 0; }
        else { fprintf(stderr, "Использование: %s [--gpu | --cpu | --default] < input\n", argv[0]); return 1; }
    }

    Input in;
    if (!readInput(in)) { fprintf(stderr, "Ошибка: не удалось прочитать входные данные\n"); return 1; }
    if (!validate(in)) return 1;

    HostScene hs;
    buildScene(in, hs);
    fprintf(stderr, "Тела: тетраэдр (%d граней, %d рёбер, %d треугольников), гексаэдр (%d, %d, %d), додекаэдр (%d, %d, %d)\n",
            hs.meshFaces[0], hs.meshEdges[0], hs.meshTris[0], hs.meshFaces[1], hs.meshEdges[1], hs.meshTris[1],
            hs.meshFaces[2], hs.meshEdges[2], hs.meshTris[2]);
    fprintf(stderr, "Треугольников: %zu, источников света: %zu, видимых огоньков: %zu\n", hs.tris.size(), hs.lights.size(), hs.beads.size());

    {
        char tmp[4096];
        snprintf(tmp, sizeof tmp, in.pattern.c_str(), 0);
        std::filesystem::path parent = std::filesystem::path(expandPath(tmp)).parent_path();
        std::error_code ec;
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }

    std::vector<RGBA> frame((size_t)in.W * in.H);
    Scene cpuScene = makeScene(hs);

#ifdef __CUDACC__
    GpuState gs;
    if (useGpu) {
        if (!gpuInit(gs, hs, in.W, in.H)) {
            fprintf(stderr, "Переход на CPU\n");
            useGpu = false;
        }
    }
#else
    if (useGpu) { fprintf(stderr, "Сборка без CUDA: используется CPU\n"); useGpu = false; }
#endif
    fprintf(stderr, "Режим: %s\n", useGpu ? "GPU" : "CPU");

    int rc = 0;
    for (int k = 0; k < in.frames; ++k) {
        Cam cam = makeCam(in, k);
        double ms = 0;
        unsigned long long rays = 0;
#ifdef __CUDACC__
        if (useGpu) {
            if (!gpuFrame(gs, cam, in.W, in.H, in.ssaa, frame, ms, rays)) { rc = 2; break; }
        } else
#endif
        cpuFrame(cpuScene, cam, in.W, in.H, in.ssaa, frame, ms, rays);

        char path[4096];
        snprintf(path, sizeof path, in.pattern.c_str(), k);
        if (!writeImage(expandPath(path), in.W, in.H, frame)) { fprintf(stderr, "Ошибка записи файла %s\n", path); rc = 3; break; }
        printf("%d\t%.3f\t%llu\n", k, ms, rays);
        fflush(stdout);
    }
#ifdef __CUDACC__
    if (gs.out) gpuFree(gs);
#endif
    return rc;
}
