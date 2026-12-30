#include "gpu_preview.h"

#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace gq {
namespace {

struct Hlsl {
    std::string error;
    bool ok() const { return error.empty(); }

    std::string num(const Expr &e) {
        if (!ok()) return "0";
        auto arg = [&](std::size_t i) { return num(*e.args[i]); };
        switch (e.kind) {
        case NodeKind::Number: {
            if (!std::isfinite(e.number)) { error = "non-finite number"; return "0"; }
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.9g", e.number);
            std::string s = buf;
            if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
                s.find('E') == std::string::npos)
                s += ".0";
            return "(" + s + "f)";
        }
        case NodeKind::Pi: return "(3.14159265f)";
        case NodeKind::E: return "(2.71828183f)";
        case NodeKind::Inf: return "(1e30f)";
        case NodeKind::Var:
            switch (e.var) {
            case Var::X: return "x";
            case Var::Y: return "y";
            case Var::R: return "r";
            case Var::Theta: return "theta";
            }
            error = "unknown variable"; return "0";
        case NodeKind::Param:
            error = "unbound parameter"; return "0";
        case NodeKind::Set:
            error = "set-valued expression is not supported by GPU preview"; return "0";
        case NodeKind::MultiInv:
            error = "multifunction expression is not supported by GPU preview"; return "0";
        case NodeKind::Gcd:
        case NodeKind::Lcm: {
            if (e.args.size() < 2) {
                error = "gcd/lcm needs two arguments"; return "0";
            }
            const char *fn = e.kind == NodeKind::Gcd
                                 ? "gq_gcd_approx" : "gq_lcm_approx";
            std::string s = std::string(fn) + "(" + arg(0) + "," + arg(1) + ")";
            for (std::size_t i = 2; i < e.args.size(); ++i)
                s = std::string(fn) + "(" + s + "," + arg(i) + ")";
            return s;
        }
        case NodeKind::Root: {
            if (e.args.size() != 2) { error = "bad root"; return "0"; }
            const Expr &idx = *e.args[0];
            const std::string v = arg(1);
            if (idx.kind == NodeKind::Number && idx.number >= 2 &&
                idx.number <= 16 && std::fabs(idx.number - std::floor(idx.number)) < 1e-9) {
                const int n = int(idx.number + 0.5);
                if (n == 2) return "sqrt(" + v + ")";
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.9gf", 1.0 / double(n));
                if (n % 2 == 1)
                    return "(((" + arg(1) + ")<0?-1.0f:1.0f)*pow(abs(" + v + ")," + buf + "))";
                return "pow(" + v + "," + buf + ")";
            }
            return "gq_root_dyn(" + arg(0) + "," + arg(1) + ")";
        }
        case NodeKind::Add: return "(" + arg(0) + "+" + arg(1) + ")";
        case NodeKind::Sub: return "(" + arg(0) + "-" + arg(1) + ")";
        case NodeKind::Mul: return "(" + arg(0) + "*" + arg(1) + ")";
        case NodeKind::Div: return "(" + arg(0) + "/" + arg(1) + ")";
        case NodeKind::Pow: return "pow(" + arg(0) + "," + arg(1) + ")";
        case NodeKind::Neg: return "(-(" + arg(0) + "))";
        case NodeKind::Abs: return "abs(" + arg(0) + ")";
        case NodeKind::Sqrt: return "sqrt(" + arg(0) + ")";
        case NodeKind::Exp: return "exp(" + arg(0) + ")";
        case NodeKind::Log: return "log(" + arg(0) + ")";
        case NodeKind::Log10: return "log10(" + arg(0) + ")";
        case NodeKind::Log2: return "log2(" + arg(0) + ")";
        case NodeKind::Sin: return "sin(" + arg(0) + ")";
        case NodeKind::Cos: return "cos(" + arg(0) + ")";
        case NodeKind::Tan: return "tan(" + arg(0) + ")";
        case NodeKind::Cot: return "gq_cot(" + arg(0) + ")";
        case NodeKind::Sec: return "gq_sec(" + arg(0) + ")";
        case NodeKind::Csc: return "gq_csc(" + arg(0) + ")";
        case NodeKind::SinQ: return "gq_sinq(" + arg(0) + ")";
        case NodeKind::CosQ: return "gq_cosq(" + arg(0) + ")";
        case NodeKind::SinD: return "gq_sind(" + arg(0) + ")";
        case NodeKind::CosD: return "gq_cosd(" + arg(0) + ")";
        case NodeKind::Asin: return "asin(" + arg(0) + ")";
        case NodeKind::Acos: return "acos(" + arg(0) + ")";
        case NodeKind::Atan: return "atan(" + arg(0) + ")";
        case NodeKind::Atan2: return "atan2(" + arg(0) + "," + arg(1) + ")";
        case NodeKind::Sinh: return "sinh(" + arg(0) + ")";
        case NodeKind::Cosh: return "cosh(" + arg(0) + ")";
        case NodeKind::Tanh: return "tanh(" + arg(0) + ")";
        case NodeKind::Asinh: return "gq_asinh(" + arg(0) + ")";
        case NodeKind::Acosh: return "gq_acosh(" + arg(0) + ")";
        case NodeKind::Atanh: return "gq_atanh(" + arg(0) + ")";
        case NodeKind::Floor: return "floor(" + arg(0) + ")";
        case NodeKind::Ceil: return "ceil(" + arg(0) + ")";
        case NodeKind::Round: return "floor((" + arg(0) + ")+0.5f)";
        case NodeKind::RoundDown: return "ceil((" + arg(0) + ")-0.5f)";
        case NodeKind::Trunc: return "gq_trunc(" + arg(0) + ")";
        case NodeKind::Sign: return "gq_sign(" + arg(0) + ")";
        case NodeKind::Min:
        case NodeKind::Max: {
            if (e.args.empty()) { error = "empty min/max"; return "0"; }
            std::string s = arg(0);
            for (std::size_t i = 1; i < e.args.size(); ++i)
                s = std::string(e.kind == NodeKind::Min ? "min(" : "max(") + s + "," + arg(i) + ")";
            return s;
        }
        case NodeKind::MinN:
        case NodeKind::MaxN: {
            if (e.args.size() < 2 || e.args.size() > 7) {
                error = "order statistics size not supported by GPU preview"; return "0";
            }
            const Expr &idx = *e.args[0];
            const int n = int(e.args.size()) - 1;
            std::string kExpr;
            if (idx.kind == NodeKind::Number && idx.number >= 1 &&
                idx.number <= n &&
                std::fabs(idx.number - std::floor(idx.number)) <= 1e-9) {
                int k = int(idx.number + 0.5);
                if (e.kind == NodeKind::MaxN)
                    k = n - k + 1; // k-th largest = (n-k+1)-th smallest
                kExpr = std::to_string(k);
            } else {
                // Evaluate the order argument per sample for preview; clamp
                // invalid orders to the available range.
                const std::string idxStr = arg(0);
                const std::string rounded =
                    "int(floor((" + idxStr + ")+0.5f))";
                if (e.kind == NodeKind::MaxN)
                    kExpr = "clamp(" + std::to_string(n + 1) + "-" + rounded +
                            ",1," + std::to_string(n) + ")";
                else
                    kExpr = "clamp(" + rounded + ",1," + std::to_string(n) + ")";
            }
            std::string s = "gq_ord" + std::to_string(n) + "(" + kExpr;
            for (int i = 1; i <= n; ++i)
                s += "," + arg(std::size_t(i));
            return s + ")";
        }
        case NodeKind::Mod:
            return "gq_mod(" + arg(0) + "," + arg(1) + ")";
        case NodeKind::Sinc: return "gq_sinc(" + arg(0) + ")";
        case NodeKind::Gamma:
            return "gq_gamma(" + arg(0) + ")";
        case NodeKind::If:
            if (e.args.size() != 3) { error = "bad if"; return "0"; }
            return "((" + pred(*e.args[0]) + ")?(" + arg(1) + "):(" + arg(2) + "))";
        case NodeKind::True: return "1.0f";
        case NodeKind::False: return "0.0f";
        default:
            error = "boolean node in arithmetic context"; return "0";
        }
    }

    std::string pred(const Expr &e) {
        if (!ok()) return "false";
        auto arg = [&](std::size_t i) { return num(*e.args[i]); };
        auto sub = [&](std::size_t i) { return pred(*e.args[i]); };
        switch (e.kind) {
        case NodeKind::True: return "true";
        case NodeKind::False: return "false";
        case NodeKind::Not:
            return e.args.empty() ? "false" : ("(!(" + sub(0) + "))");
        case NodeKind::And: {
            if (e.args.empty()) return "true";
            std::string s = "(" + sub(0) + ")";
            for (std::size_t i = 1; i < e.args.size(); ++i)
                s += "&&(" + sub(i) + ")";
            return s;
        }
        case NodeKind::Or: {
            if (e.args.empty()) return "false";
            std::string s = "(" + sub(0) + ")";
            for (std::size_t i = 1; i < e.args.size(); ++i)
                s += "||(" + sub(i) + ")";
            return s;
        }
        case NodeKind::If:
            if (e.args.size() != 3) { error = "bad boolean if"; return "false"; }
            return "((" + sub(0) + ")?(" + sub(1) + "):(" + sub(2) + "))";
        case NodeKind::Eq:
        case NodeKind::Ne:
        case NodeKind::Lt:
        case NodeKind::Le:
        case NodeKind::Gt:
        case NodeKind::Ge: {
            if (e.args.size() != 2) { error = "bad comparison"; return "false"; }
            const std::string a = arg(0), b = arg(1);
            switch (e.kind) {
            case NodeKind::Eq: return "gq_eq(" + a + "," + b + ")";
            case NodeKind::Ne: return "(!gq_eq(" + a + "," + b + "))";
            case NodeKind::Lt: return "((" + a + ")<(" + b + "))";
            case NodeKind::Le: return "((" + a + ")<=(" + b + "))";
            case NodeKind::Gt: return "((" + a + ")>(" + b + "))";
            case NodeKind::Ge: return "((" + a + ")>=(" + b + "))";
            default: break;
            }
            break;
        }
        default:
            error = "arithmetic node in boolean context"; return "false";
        }
        return "false";
    }
};

const char *kPrelude = R"HLSL(
cbuffer GqParams : register(b0) {
    float xmin;
    float xmax;
    float ymin;
    float ymax;
    uint width;
    uint height;
    uint pad0;
    uint pad1;
};
RWStructuredBuffer<uint> gqMask : register(u0);

float gq_cot(float a) { return cos(a) / sin(a); }
float gq_sec(float a) { return 1.0f / cos(a); }
float gq_csc(float a) { return 1.0f / sin(a); }
// Square (q) trigonometric functions have period 8 and are a trapezoid:
// the triangle wave of amplitude 2 clipped to [-1,1].  Diamond (d) ones have
// period 4 and are the triangle wave itself.
float gq_sinq(float a) { float s = clamp(sin(0.7853981633974483f * a), -1.0f, 1.0f); return clamp(1.2732395447351627f * asin(s), -1.0f, 1.0f); }
float gq_cosq(float a) { float c = clamp(cos(0.7853981633974483f * a), -1.0f, 1.0f); return clamp(1.2732395447351627f * asin(c), -1.0f, 1.0f); }
float gq_sind(float a) { float s = clamp(sin(1.5707963267948966f * a), -1.0f, 1.0f); return 0.6366197723675814f * asin(s); }
float gq_cosd(float a) { float c = clamp(cos(1.5707963267948966f * a), -1.0f, 1.0f); return 0.6366197723675814f * asin(c); }
float gq_asinh(float a) { return log(a + sqrt(a * a + 1.0f)); }
float gq_acosh(float a) { return log(a + sqrt(max(a * a - 1.0f, 0.0f))); }
float gq_atanh(float a) { return 0.5f * log((1.0f + a) / (1.0f - a)); }
float gq_trunc(float a) { return a < 0.0f ? ceil(a) : floor(a); }
float gq_sign(float a) { return a > 0.0f ? 1.0f : (a < 0.0f ? -1.0f : 0.0f); }
float gq_mod(float a, float b) {
    float bb = abs(b);
    return bb == 0.0f ? 0.0f : a - bb * floor(a / bb);
}
int gq_int_gcd(int a, int b) {
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b != 0) { int t = a % b; a = b; b = t; }
    return a;
}
float2 gq_best_rational(float x, int maxDen) {
    x = min(abs(x), 10000.0f);
    int h0 = 0, h1 = 1, k0 = 1, k1 = 0;
    float v = x;
    for (int i = 0; i < 12; i++) {
        int a = (int)floor(v);
        if (a < 0) a = 0;
        int h2 = a * h1 + h0;
        int k2 = a * k1 + k0;
        if (k2 > maxDen || k2 <= 0) break;
        h0 = h1; h1 = h2; k0 = k1; k1 = k2;
        float frac = v - float(a);
        if (frac < 1e-6f) break;
        v = 1.0f / frac;
        if (v > 1.0e9f) break;
    }
    if (k1 <= 0) { h1 = 0; k1 = 1; }
    return float2(float(h1), float(k1));
}
float gq_gcd_approx(float a, float b) {
    a = abs(a); b = abs(b);
    if (a == 0.0f && b == 0.0f) return 0.0f;
    if (a == 0.0f) return b;
    if (b == 0.0f) return a;
    float2 ra = gq_best_rational(a, 256);
    float2 rb = gq_best_rational(b, 256);
    int p1 = (int)ra.x, q1 = (int)max(ra.y, 1.0f);
    int p2 = (int)rb.x, q2 = (int)max(rb.y, 1.0f);
    int g = gq_int_gcd(p1, p2);
    int l = (q1 / max(gq_int_gcd(q1, q2), 1)) * q2;
    return float(g) / float(max(l, 1));
}
float gq_lcm_approx(float a, float b) {
    a = abs(a); b = abs(b);
    if (a == 0.0f || b == 0.0f) return 0.0f;
    float2 ra = gq_best_rational(a, 256);
    float2 rb = gq_best_rational(b, 256);
    int p1 = (int)ra.x, q1 = (int)max(ra.y, 1.0f);
    int p2 = (int)rb.x, q2 = (int)max(rb.y, 1.0f);
    int g = gq_int_gcd(p1, p2);
    int l = (p1 / max(g, 1)) * p2;
    int qg = max(gq_int_gcd(q1, q2), 1);
    return float(l) / float(qg);
}
float gq_root_dyn(float n, float x) {
    if (n == 0.0f) return 0.0f;
    float nn = abs(n);
    if (n < 0.0f) {
        if (x == 0.0f) return 0.0f;
        x = 1.0f / x;
    }
    int k = (int)floor(nn + 0.5f);
    bool odd = abs(nn - float(k)) < 1e-3f && (k % 2) != 0;
    if (x < 0.0f) {
        if (odd) return -pow(-x, 1.0f / nn);
        return 0.0f;
    }
    return pow(x, 1.0f / nn);
}
float gq_sinc(float a) { return a == 0.0f ? 1.0f : sin(3.14159265f * a) / (3.14159265f * a); }
float gq_gamma_pos(float z) {
    z -= 1.0f;
    float x = 0.99999999999980993f;
    x += 676.5203681218851f / (z + 1.0f);
    x += -1259.1392167224028f / (z + 2.0f);
    x += 771.32342877765313f / (z + 3.0f);
    x += -176.61502916214059f / (z + 4.0f);
    x += 12.507343278686905f / (z + 5.0f);
    x += -0.13857109526572012f / (z + 6.0f);
    x += 9.9843695780195716e-6f / (z + 7.0f);
    x += 1.5056327351493116e-7f / (z + 8.0f);
    float t = z + 7.5f;
    return sqrt(6.283185307179586f) * pow(t, z + 0.5f) * exp(-t) * x;
}
float gq_gamma(float z) {
    if (z < 0.5f) return 3.141592653589793f / (sin(3.141592653589793f * z) * gq_gamma_pos(1.0f - z));
    return gq_gamma_pos(z);
}
float gq_ord2(int k, float a, float b) { float v[2] = {a, b}; if (v[0] > v[1]) { float t=v[0]; v[0]=v[1]; v[1]=t; } return v[k-1]; }
float gq_ord3(int k, float a, float b, float c) { float v[3] = {a,b,c}; for (int i=0;i<3;i++) for (int j=i+1;j<3;j++) if (v[j]<v[i]) { float t=v[i]; v[i]=v[j]; v[j]=t; } return v[k-1]; }
float gq_ord4(int k, float a, float b, float c, float d) { float v[4] = {a,b,c,d}; for (int i=0;i<4;i++) for (int j=i+1;j<4;j++) if (v[j]<v[i]) { float t=v[i]; v[i]=v[j]; v[j]=t; } return v[k-1]; }
float gq_ord5(int k, float a, float b, float c, float d, float e) { float v[5] = {a,b,c,d,e}; for (int i=0;i<5;i++) for (int j=i+1;j<5;j++) if (v[j]<v[i]) { float t=v[i]; v[i]=v[j]; v[j]=t; } return v[k-1]; }
float gq_ord6(int k, float a, float b, float c, float d, float e, float f) { float v[6] = {a,b,c,d,e,f}; for (int i=0;i<6;i++) for (int j=i+1;j<6;j++) if (v[j]<v[i]) { float t=v[i]; v[i]=v[j]; v[j]=t; } return v[k-1]; }
float gq_ord7(int k, float a, float b, float c, float d, float e, float f, float g) { float v[7] = {a,b,c,d,e,f,g}; for (int i=0;i<7;i++) for (int j=i+1;j<7;j++) if (v[j]<v[i]) { float t=v[i]; v[i]=v[j]; v[j]=t; } return v[k-1]; }
bool gq_eq(float a, float b) {
    float t = 1e-3f;
    return abs(a - b) <= t;
}
)HLSL";

struct Dev {
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    std::string name;
    ~Dev() {
        if (context) context->Release();
        if (device) device->Release();
    }
};

bool createDevice(Dev &d, std::string &err) {
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                  D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                   levels, 4, D3D11_SDK_VERSION,
                                   &d.device, &d.level, &d.context);
    if (FAILED(hr) || !d.device || !d.context) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "D3D11CreateDevice failed: 0x%08X", unsigned(hr));
        err = buf;
        return false;
    }
    IDXGIDevice *dxgiDev = nullptr;
    if (SUCCEEDED(d.device->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgiDev)) && dxgiDev) {
        IDXGIAdapter *adapter = nullptr;
        if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                char name[256] = {};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                char buf[256];
                std::snprintf(buf, sizeof(buf), "%s (feature level 0x%x)", name, unsigned(d.level));
                d.name = buf;
            }
            adapter->Release();
        }
        dxgiDev->Release();
    }
    if (d.name.empty()) d.name = "Direct3D 11 hardware device";
    return true;
}

struct SharedDevice {
    Dev dev;
    bool tried = false;
    bool ok = false;
    std::string err;
    struct Buffers {
        UINT count = 0;
        ID3D11Buffer *outBuf = nullptr;
        ID3D11UnorderedAccessView *uav = nullptr;
        ID3D11Buffer *stage = nullptr;
        ID3D11Buffer *cbuf = nullptr;
    } buffers;
    std::unordered_map<std::string, ID3D11ComputeShader *> shaders;
};

std::mutex g_deviceMutex;
SharedDevice g_shared;

bool ensureDevice(std::string &err) {
    if (!g_shared.tried) {
        g_shared.tried = true;
        g_shared.ok = createDevice(g_shared.dev, g_shared.err);
    }
    if (!g_shared.ok) {
        err = g_shared.err;
        return false;
    }
    return true;
}

ID3DBlob *compileShader(const std::string &source, std::string &err) {
    ID3DBlob *blob = nullptr;
    ID3DBlob *msg = nullptr;
    HRESULT hr = D3DCompile(source.data(), source.size(), "gq_preview", nullptr, nullptr,
                            "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                            &blob, &msg);
    if (msg) {
        if (FAILED(hr)) {
            err.assign(static_cast<const char *>(msg->GetBufferPointer()), msg->GetBufferSize());
        }
        msg->Release();
    }
    if (FAILED(hr) || !blob) {
        if (err.empty()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "shader compile failed: 0x%08X", unsigned(hr));
            err = buf;
        }
        if (blob) blob->Release();
        return nullptr;
    }
    return blob;
}

} // namespace

bool gpuPreviewAvailable(std::string *info) {
    std::lock_guard<std::mutex> lock(g_deviceMutex);
    std::string err;
    if (!ensureDevice(err)) {
        if (info) *info = err;
        return false;
    }
    if (info) *info = g_shared.dev.name;
    return true;
}

bool gpuPreview(const Relation &rel, const GpuPreviewOptions &opts,
                GpuPreviewResult &out) {
    const auto t0 = std::chrono::steady_clock::now();
    out = GpuPreviewResult{};
    out.width = opts.width;
    out.height = opts.height;
    if (!rel.root) { out.error = "empty relation"; return false; }
    if (opts.width <= 0 || opts.height <= 0) { out.error = "invalid size"; return false; }
    if (opts.width > 8192 || opts.height > 8192) { out.error = "size too large"; return false; }
    if (!(opts.xmin < opts.xmax) || !(opts.ymin < opts.ymax)) {
        out.error = "invalid view bounds"; return false;
    }

    Hlsl hlsl;
    std::string body;
    const Expr &root = *rel.root;
    const bool residualRoot =
        (root.kind == NodeKind::Eq || root.kind == NodeKind::Ne) &&
        root.args.size() == 2 && !exprIsBoolean(*root.args[0]) &&
        !exprIsBoolean(*root.args[1]);
    if (residualRoot) {
        const std::string a = hlsl.num(*root.args[0]);
        const std::string b = hlsl.num(*root.args[1]);
        if (!hlsl.ok()) { out.error = hlsl.error; return false; }
        body = std::string(kPrelude) +
            "float gq_eval(float x, float y) {\n"
            "    float r = sqrt(x * x + y * y);\n"
            "    float theta = atan2(y, x);\n"
            "    return (" + a + ") - (" + b + ");\n"
            "}\n"
            "[numthreads(64,1,1)]\n"
            "void main(uint3 id : SV_DispatchThreadID) {\n"
            "    uint idx = id.x;\n"
            "    if (idx >= width * height) return;\n"
            "    uint px = idx % width;\n"
            "    uint py = idx / width;\n"
            "    float dx = (xmax - xmin) / float(width);\n"
            "    float dy = (ymax - ymin) / float(height);\n"
            "    float x0 = xmin + (float(px) + 0.25f) * dx;\n"
            "    float x1 = xmin + (float(px) + 0.75f) * dx;\n"
            "    float y0 = ymax - (float(py) + 0.25f) * dy;\n"
            "    float y1 = ymax - (float(py) + 0.75f) * dy;\n"
            "    float a = gq_eval(x0, y0);\n"
            "    float b = gq_eval(x1, y0);\n"
            "    float c = gq_eval(x0, y1);\n"
            "    float d = gq_eval(x1, y1);\n"
            "    float mn = min(min(a, b), min(c, d));\n"
            "    float mx = max(max(a, b), max(c, d));\n"
            "    float am = min(min(abs(a), abs(b)), min(abs(c), abs(d)));\n"
            "    bool curve = (mn < 0.0f && mx > 0.0f) || (am <= 1e-3f);\n"
            "    uint state;\n" +
            std::string(root.kind == NodeKind::Eq
                ? "    state = curve ? 1u : 0u;\n"
                : "    state = curve ? 2u : 1u;\n") +
            "    gqMask[idx] = state;\n"
            "}\n";
    } else {
        const std::string p = hlsl.pred(root);
        if (!hlsl.ok()) { out.error = hlsl.error; return false; }
        body = std::string(kPrelude) +
            "bool gq_eval(float x, float y) {\n"
            "    float r = sqrt(x * x + y * y);\n"
            "    float theta = atan2(y, x);\n"
            "    return " + p + ";\n"
            "}\n"
            "[numthreads(64,1,1)]\n"
            "void main(uint3 id : SV_DispatchThreadID) {\n"
            "    uint idx = id.x;\n"
            "    if (idx >= width * height) return;\n"
            "    uint px = idx % width;\n"
            "    uint py = idx / width;\n"
            "    float dx = (xmax - xmin) / float(width);\n"
            "    float dy = (ymax - ymin) / float(height);\n"
            "    float x0 = xmin + (float(px) + 0.25f) * dx;\n"
            "    float x1 = xmin + (float(px) + 0.75f) * dx;\n"
            "    float y0 = ymax - (float(py) + 0.25f) * dy;\n"
            "    float y1 = ymax - (float(py) + 0.75f) * dy;\n"
            "    bool a = gq_eval(x0, y0);\n"
            "    bool b = gq_eval(x1, y0);\n"
            "    bool c = gq_eval(x0, y1);\n"
            "    bool d = gq_eval(x1, y1);\n"
            "    uint state;\n"
            "    if (a && b && c && d) state = 1u;\n"
            "    else if (!a && !b && !c && !d) state = 0u;\n"
            "    else state = 2u;\n"
            "    gqMask[idx] = state;\n"
            "}\n";
    }
    out.hlsl = body;

    std::unique_lock<std::mutex> lock(g_deviceMutex);
    std::string err;
    if (!ensureDevice(err)) { out.error = err; return false; }
    Dev &dev = g_shared.dev;
    out.device = dev.name;

    const auto tc0 = std::chrono::steady_clock::now();
    ID3D11ComputeShader *cs = nullptr;
    auto sit = g_shared.shaders.find(body);
    if (sit != g_shared.shaders.end()) {
        cs = sit->second;
        out.compile_ms = 0.0;
    } else {
        // Every distinct expression compiles its own shader.  Editing an
        // expression in a loop used to grow the process without bound; cap
        // the cache and release the old shaders when it is full.
        if (g_shared.shaders.size() >= 64) {
            for (auto &entry : g_shared.shaders)
                if (entry.second)
                    entry.second->Release();
            g_shared.shaders.clear();
        }
        ID3DBlob *blob = compileShader(body, err);
        out.compile_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tc0).count();
        if (!blob) { out.error = err; return false; }
        HRESULT hr = dev.device->CreateComputeShader(blob->GetBufferPointer(),
                                                     blob->GetBufferSize(), nullptr, &cs);
        blob->Release();
        if (FAILED(hr) || !cs) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "CreateComputeShader failed: 0x%08X", unsigned(hr));
            out.error = buf;
            return false;
        }
        g_shared.shaders.emplace(body, cs);
    }

    const UINT count = UINT(opts.width) * UINT(opts.height);
    auto &bufs = g_shared.buffers;
    HRESULT hr = S_OK;
    if (bufs.count != count) {
        if (bufs.cbuf) bufs.cbuf->Release();
        if (bufs.stage) bufs.stage->Release();
        if (bufs.uav) bufs.uav->Release();
        if (bufs.outBuf) bufs.outBuf->Release();
        bufs = SharedDevice::Buffers{};
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = count * sizeof(UINT);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = sizeof(UINT);
        hr = dev.device->CreateBuffer(&bd, nullptr, &bufs.outBuf);
        if (FAILED(hr) || !bufs.outBuf) { out.error = "CreateBuffer (output) failed"; return false; }
        D3D11_UNORDERED_ACCESS_VIEW_DESC uavd{};
        uavd.Format = DXGI_FORMAT_UNKNOWN;
        uavd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uavd.Buffer.NumElements = count;
        hr = dev.device->CreateUnorderedAccessView(bufs.outBuf, &uavd, &bufs.uav);
        if (FAILED(hr) || !bufs.uav) { out.error = "CreateUAV failed"; return false; }
        D3D11_BUFFER_DESC sbd = bd;
        sbd.Usage = D3D11_USAGE_STAGING;
        sbd.BindFlags = 0;
        sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sbd.MiscFlags = 0;
        hr = dev.device->CreateBuffer(&sbd, nullptr, &bufs.stage);
        if (FAILED(hr) || !bufs.stage) { out.error = "CreateBuffer (staging) failed"; return false; }
        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = 32; // Params below is 8 x 4 bytes
        cbd.Usage = D3D11_USAGE_DEFAULT;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr = dev.device->CreateBuffer(&cbd, nullptr, &bufs.cbuf);
        if (FAILED(hr) || !bufs.cbuf) { out.error = "CreateBuffer (constants) failed"; return false; }
        bufs.count = count;
    }

    struct Params {
        float xmin, xmax, ymin, ymax;
        UINT width, height, pad0, pad1;
    };
    Params params{};
    params.xmin = float(opts.xmin);
    params.xmax = float(opts.xmax);
    params.ymin = float(opts.ymin);
    params.ymax = float(opts.ymax);
    params.width = UINT(opts.width);
    params.height = UINT(opts.height);
    dev.context->UpdateSubresource(bufs.cbuf, 0, nullptr, &params, 0, 0);

    const auto tg0 = std::chrono::steady_clock::now();
    dev.context->CSSetShader(cs, nullptr, 0);
    dev.context->CSSetConstantBuffers(0, 1, &bufs.cbuf);
    dev.context->CSSetUnorderedAccessViews(0, 1, &bufs.uav, nullptr);
    dev.context->Dispatch((count + 63) / 64, 1, 1);
    dev.context->CopyResource(bufs.stage, bufs.outBuf);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = dev.context->Map(bufs.stage, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || !mapped.pData) { out.error = "Map readback failed"; return false; }
    out.state.resize(count);
    const UINT *src = static_cast<const UINT *>(mapped.pData);
    for (UINT i = 0; i < count; ++i) {
        const UINT v = src[i];
        const unsigned char s = v == 1 ? 1 : (v == 2 ? 2 : 0);
        out.state[i] = s;
        if (s == 1) ++out.pixels_true;
        else if (s == 2) ++out.pixels_uncertain;
    }
    dev.context->Unmap(bufs.stage, 0);
    out.total_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    (void)tg0;
    return true;
}

} // namespace gq
