#include "payload.h"

#include "gq_c.h"
#include "gpu_preview.h"
#include "png_writer.h"
#include "utf8_io.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void usage() {
    std::cerr << "usage:\n"
              << "  gqcli parse <relation>\n"
              << "  gqcli render <relation> <out.png> [xmin xmax ymin ymax width height timeout_ms] [--json]\n"
              << "  gqcli render-aa <relation> <out.png> [--range x0 x1 y0 y1] [--size w h]\n"
              << "                   [--timeout ms] [--depth d] [--aa 1..4] [--alpha-raw file] [--json]\n"
              << "  gqcli progress <relation> [xmin xmax ymin ymax width height target_percent] [--json]\n"
              << "  gqcli gpu-preview <relation> <out.png> [xmin xmax ymin ymax width height]\n"
              << "  gqcli gpu-info\n"
              << "every render command accepts --bind normal|compat (default normal);\n"
              << "--json prints one JSON object instead of key=value text.\n";
}

struct ProgressPrint {
    int pass = 0;
    bool json = false;
};

int printProgress(const unsigned char *, int width, int height,
                  const GqStats *stats, void *user) {
    auto *ctx = static_cast<ProgressPrint *>(user);
    ++ctx->pass;
    const long long total = static_cast<long long>(width) * height;
    const double coverage = total > 0
        ? 100.0 * double(total - stats->pixels_uncertain) / double(total) : 100.0;
    if (ctx->json) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "{\"pass\":%d,\"coverage\":%.3f,\"true\":%d,"
                      "\"uncertain\":%d,\"complete\":%s,\"timed_out\":%s,"
                      "\"evals\":%llu,\"ms\":%.3f}",
                      ctx->pass, coverage, stats->pixels_true,
                      stats->pixels_uncertain,
                      stats->complete ? "true" : "false",
                      stats->timed_out ? "true" : "false",
                      stats->eval_count, stats->time_ms);
        std::cout << buf << "\n";
    } else {
        std::cout << "pass=" << ctx->pass << " coverage=" << coverage
                  << " true=" << stats->pixels_true
                  << " uncertain=" << stats->pixels_uncertain
                  << " complete=" << stats->complete
                  << " timed_out=" << stats->timed_out
                  << " evals=" << stats->eval_count
                  << " ms=" << stats->time_ms << "\n";
    }
    return 1;
}

struct Provenance {
    std::vector<std::string> keys;
    std::vector<std::string> values;
    std::vector<const char *> keyPtrs;
    std::vector<const char *> valuePtrs;
    void add(const char *key, std::string value) {
        keys.push_back(key);
        values.push_back(std::move(value));
    }
    void finish() {
        keyPtrs.reserve(keys.size());
        valuePtrs.reserve(values.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            keyPtrs.push_back(keys[i].c_str());
            valuePtrs.push_back(values[i].c_str());
        }
    }
};

int writePngWithProvenance(const char *path,
                           const std::vector<unsigned char> &rgba,
                           int width, int height, const char *source,
                           double xmin, double xmax, double ymin, double ymax,
                           const GqStats &stats) {
    char buf[320];
    Provenance p;
    p.add("Software", "GrafeqReborn");
    p.add("Source", source);
    std::snprintf(buf, sizeof(buf), "[%.17g, %.17g] x [%.17g, %.17g]",
                  xmin, xmax, ymin, ymax);
    p.add("Range", buf);
    std::snprintf(buf, sizeof(buf), "%dx%d", width, height);
    p.add("Size", buf);
    std::snprintf(buf, sizeof(buf),
                  "depth=%d aa=%d complete=%d timed_out=%d stop=%s true=%d "
                  "partial=%d uncertain=%d evals=%llu ms=%.1f",
                  stats.max_depth_reached, stats.antialias, stats.complete,
                  stats.timed_out, gq_stop_reason_name(stats.stop_reason),
                  stats.pixels_true, stats.pixels_partial,
                  stats.pixels_uncertain, stats.eval_count, stats.time_ms);
    p.add("Comment", buf);
    p.finish();
    return gq_write_png_meta(path, rgba.data(), width, height,
                             p.keyPtrs.data(), p.valuePtrs.data(),
                             int(p.keyPtrs.size()));
}

std::string jsonQuote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof(b), "\\u%04x", c);
                out += b;
            } else {
                out += char(c);
            }
        }
    }
    out += "\"";
    return out;
}

std::string statsJson(const char *type, const GqStats &s, int width,
                       int height, double xmin, double xmax, double ymin,
                       double ymax) {
    char b[768];
    std::snprintf(b, sizeof(b),
                  "{\"ok\":true,\"type\":%s,\"width\":%d,\"height\":%d,"
                  "\"xmin\":%.17g,\"xmax\":%.17g,\"ymin\":%.17g,"
                  "\"ymax\":%.17g,\"aa\":%d,\"depth\":%d,\"true\":%d,"
                  "\"partial\":%d,\"uncertain\":%d,\"complete\":%s,"
                  "\"timed_out\":%s,\"stop\":%s,\"evals\":%llu,"
                  "\"ms\":%.3f}",
                  jsonQuote(type).c_str(), width, height, xmin, xmax, ymin,
                  ymax, s.antialias, s.max_depth_reached, s.pixels_true,
                  s.pixels_partial, s.pixels_uncertain,
                  s.complete ? "true" : "false",
                  s.timed_out ? "true" : "false",
                  jsonQuote(gq_stop_reason_name(s.stop_reason)).c_str(),
                  s.eval_count, s.time_ms);
    return b;
}

int fail(bool json, const std::string &msg, int code = 1) {
    if (json)
        std::cout << "{\"ok\":false,\"error\":" << jsonQuote(msg) << "}\n";
    else
        std::cerr << msg << "\n";
    return code;
}
// Name the failure's reason alongside the sentence, the way the GUI export
// report does: "message [reason]".  Must be called while gq_last_error()
// still holds the failing call's code.
std::string withReason(const std::string &msg) {
    const int code = gq_last_error();
    if (code == GQ_OK)
        return msg;
    return msg + " [" + gq_strerror(code) + "]";
}

} // namespace

int runCli(int argc, char **argv) {
    // Unpack the embedded FLINT runtime before the first delay-loaded call.
    payload::prepare();
    // Pull the global flags out first so every subcommand sees plain
    // positional arguments: --bind sets the parse binding (before any
    // parse), --json switches the stats report from key=value to JSON.
    std::vector<char *> args;
    args.reserve(static_cast<std::size_t>(argc));
    bool json = false;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        if (i >= 3 && a == "--bind" && i + 1 < argc) {
            const std::string mode = argv[++i];
            if (mode == "normal")
                gq_set_binding_mode(1);
            else if (mode == "compat")
                gq_set_binding_mode(0);
            else {
                std::cerr << "unknown binding mode: " << mode
                          << " (expected normal or compat)\n";
                return 2;
            }
            continue;
        }
        if (i >= 3 && a == "--json") {
            json = true;
            continue;
        }
        args.push_back(argv[i]);
    }
    argc = int(args.size());
    argv = args.data();
    if (argc >= 2 && std::string(argv[1]) == "gpu-info") {
        std::string info;
        if (gq::gpuPreviewAvailable(&info))
            std::cout << "gpu: " << info << "\n";
        else
            std::cout << "gpu unavailable: " << info << "\n";
        return 0;
    }
    if (argc < 3) {
        usage();
        return 2;
    }
    const std::string command = argv[1];
    const char *source = argv[2];
    char errBuf[512] = {};
    char typeBuf[64] = {};
    if (!gq_parse(source, errBuf, int(sizeof(errBuf)), typeBuf, int(sizeof(typeBuf)))) {
        return fail(json, std::string("parse error: ") + errBuf);
    }
    if (command == "parse") {
        std::cout << "ok type=" << typeBuf << "\n";
        return 0;
    }
    if (command == "progress") {
        double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
        int width = 320, height = 320;
        double target = 99.9;
        if (argc >= 10) {
            try {
                xmin = std::stod(argv[3]);
                xmax = std::stod(argv[4]);
                ymin = std::stod(argv[5]);
                ymax = std::stod(argv[6]);
                width = std::stoi(argv[7]);
                height = std::stoi(argv[8]);
                target = std::stod(argv[9]);
            } catch (const std::exception &) {
                return fail(json, "invalid progress option", 2);
            }
        } else if (argc != 3) {
            std::cerr << "usage: gqcli progress <relation> [xmin xmax ymin ymax width height target_percent]\n";
            return 2;
        }
        ProgressPrint ctx;
        ctx.json = json;
        GqStats stats{};
        stats.struct_size = int(sizeof(stats));
        if (!gq_render_progressive(source, xmin, xmax, ymin, ymax, width, height,
                                   -1, target, printProgress, &ctx,
                                   nullptr, 0, errBuf, int(sizeof(errBuf)),
                                   typeBuf, int(sizeof(typeBuf)), &stats)) {
            std::cerr << "render error: " << errBuf << "\n";
            return 1;
        }
        std::cout << "ok type=" << typeBuf << " passes=" << ctx.pass << "\n";
        return 0;
    }
    if (command == "gpu-preview") {
        if (argc < 4) {
            usage();
            return 2;
        }
        gq::GpuPreviewOptions opts;
        if (argc >= 10) {
            try {
                opts.xmin = std::stod(argv[4]);
                opts.xmax = std::stod(argv[5]);
                opts.ymin = std::stod(argv[6]);
                opts.ymax = std::stod(argv[7]);
                opts.width = std::stoi(argv[8]);
                opts.height = std::stoi(argv[9]);
            } catch (const std::exception &) {
                return fail(json, "invalid gpu-preview option", 2);
            }
        } else if (argc != 4) {
            std::cerr << "usage: gqcli gpu-preview <relation> <out.png> [xmin xmax ymin ymax width height]\n";
            return 2;
        }
        gq::Relation rel;
        gq::ParseError perr;
        if (!gq::parseRelation(source, rel, perr)) {
            return fail(json, "parse error at " + std::to_string(perr.pos) +
                                ": " + perr.message);
        }
        gq::GpuPreviewResult res;
        if (!gq::gpuPreview(rel, opts, res)) {
            return fail(json, "gpu preview error: " + res.error);
        }
        std::vector<unsigned char> rgba(size_t(res.width) * size_t(res.height) * 4, 255);
        for (size_t i = 0; i < res.state.size(); ++i) {
            const unsigned char s = res.state[i];
            if (s == 1) {
                rgba[i * 4] = 20; rgba[i * 4 + 1] = 30; rgba[i * 4 + 2] = 45;
            } else if (s == 2) {
                rgba[i * 4] = 90; rgba[i * 4 + 1] = 120; rgba[i * 4 + 2] = 160;
            }
        }
        const int pngResult =
            gq_write_png_ex(argv[3], rgba.data(), res.width, res.height);
        if (pngResult != GQ_PNG_OK) {
            return fail(json, std::string("could not write PNG: ") +
                                 gq_png_result_name(pngResult));
        }
        std::cout << "ok gpu true=" << res.pixels_true
                  << " uncertain=" << res.pixels_uncertain
                  << " compile_ms=" << res.compile_ms
                  << " total_ms=" << res.total_ms
                  << " device=" << res.device << "\n";
        return 0;
    }
    if ((command != "render" && command != "render-aa") || argc < 4) {
        usage();
        return 2;
    }
    // The export path: supersampled, no preview dithering, no time limit
    // unless asked for.  Reports exactly how exact the result is.
    if (command == "render-aa") {
        if (argc < 4) {
            usage();
            return 2;
        }
        double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
        int width = 1600, height = 1200, timeoutMs = -1, depth = 16, aa = 2;
        std::string alphaRaw;
        for (int i = 4; i < argc; ++i) {
            const std::string opt = argv[i];
            try {
                if (opt == "--range" && i + 4 < argc) {
                    xmin = std::stod(argv[++i]);
                    xmax = std::stod(argv[++i]);
                    ymin = std::stod(argv[++i]);
                    ymax = std::stod(argv[++i]);
                } else if (opt == "--size" && i + 2 < argc) {
                    width = std::stoi(argv[++i]);
                    height = std::stoi(argv[++i]);
                } else if (opt == "--timeout" && i + 1 < argc) {
                    timeoutMs = std::stoi(argv[++i]);
                } else if (opt == "--depth" && i + 1 < argc) {
                    depth = std::stoi(argv[++i]);
                } else if (opt == "--aa" && i + 1 < argc) {
                    aa = std::stoi(argv[++i]);
                } else if (opt == "--alpha-raw" && i + 1 < argc) {
                    alphaRaw = argv[++i];
                } else {
                    return fail(json, "unknown render-aa option: " + opt, 2);
                }
            } catch (const std::exception &) {
                return fail(json, "invalid numeric render-aa option", 2);
            }
        }
        if (width < 1 || height < 1 || width > 8192 || height > 8192) {
            return fail(json, "size must be 1..8192", 2);
        }
        std::vector<unsigned char> rgba(size_t(width) * size_t(height) * 4, 0);
        GqStats stats{};
        stats.struct_size = int(sizeof(stats));
        if (!gq_render_ex(source, xmin, xmax, ymin, ymax, width, height, timeoutMs,
                          depth, aa, rgba.data(), int(rgba.size()),
                          errBuf, int(sizeof(errBuf)), typeBuf, int(sizeof(typeBuf)),
                          &stats)) {
            return fail(json, withReason(std::string("render error: ") + errBuf));
        }
        // Ink coverage on white: the alpha channel is the measured fraction of
        // the pixel that is inside the relation.
        std::vector<unsigned char> out(size_t(width) * size_t(height) * 4, 255);
        for (size_t i = 0; i < rgba.size(); i += 4) {
            const unsigned char ink = static_cast<unsigned char>(255 - rgba[i + 3]);
            out[i] = ink;
            out[i + 1] = ink;
            out[i + 2] = ink;
        }
        const int pngResult = writePngWithProvenance(argv[3], out, width, height,
                                                     source, xmin, xmax, ymin,
                                                     ymax, stats);
        if (pngResult != GQ_PNG_OK) {
            return fail(json, std::string("could not write PNG: ") +
                                 gq_png_result_name(pngResult));
        }
        if (!alphaRaw.empty()) {
            std::vector<unsigned char> alpha(size_t(width) * size_t(height));
            for (size_t i = 0, p = 0; i < rgba.size(); i += 4, ++p)
                alpha[p] = rgba[i + 3];
            FILE *f = gq_fopen_utf8(alphaRaw.c_str(), "wb");
            if (!f) {
                std::cerr << "could not open alpha dump\n";
                return 1;
            }
            std::fwrite(alpha.data(), 1, alpha.size(), f);
            std::fclose(f);
        }
        if (json) {
            std::cout << statsJson(typeBuf, stats, width, height, xmin, xmax,
                                   ymin, ymax) << "\n";
        } else {
            std::cout << "ok type=" << typeBuf << " aa=" << stats.antialias
                      << " depth=" << stats.max_depth_reached
                      << " true=" << stats.pixels_true
                      << " partial=" << stats.pixels_partial
                      << " uncertain=" << stats.pixels_uncertain
                      << " stop=" << gq_stop_reason_name(stats.stop_reason)
                      << " complete=" << stats.complete
                      << " timed_out=" << stats.timed_out
                      << " evals=" << stats.eval_count
                      << " ms=" << stats.time_ms << "\n";
        }
        return 0;
    }

    if (command == "render") {
        double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
        int width = 640, height = 640, timeoutMs = 4000;
        if (argc >= 11) {
            try {
                xmin = std::stod(argv[4]);
                xmax = std::stod(argv[5]);
                ymin = std::stod(argv[6]);
                ymax = std::stod(argv[7]);
                width = std::stoi(argv[8]);
                height = std::stoi(argv[9]);
                timeoutMs = std::stoi(argv[10]);
            } catch (const std::exception &) {
                return fail(json, "invalid numeric render option", 2);
            }
        }
        std::vector<unsigned char> mask(size_t(width) * size_t(height) * 4, 0);
        GqStats stats{};
        stats.struct_size = int(sizeof(stats));
        if (!gq_render(source, xmin, xmax, ymin, ymax, width, height, timeoutMs,
                       mask.data(), int(mask.size()),
                       errBuf, int(sizeof(errBuf)), typeBuf, int(sizeof(typeBuf)), &stats)) {
            return fail(json, withReason(std::string("render error: ") + errBuf));
        }
        std::vector<unsigned char> rgba(size_t(width) * size_t(height) * 4, 255);
        for (size_t i = 0; i < mask.size(); i += 4) {
            const unsigned char a = mask[i + 3];
            if (a == 255) {
                rgba[i] = 20; rgba[i + 1] = 30; rgba[i + 2] = 45;
            } else if (a == 105) {
                rgba[i] = 90; rgba[i + 1] = 120; rgba[i + 2] = 160;
            } else {
                rgba[i] = 255; rgba[i + 1] = 255; rgba[i + 2] = 255;
            }
        }
        const int pngResult = writePngWithProvenance(argv[3], rgba, width, height,
                                                     source, xmin, xmax, ymin,
                                                     ymax, stats);
        if (pngResult != GQ_PNG_OK) {
            return fail(json, std::string("could not write PNG: ") +
                                 gq_png_result_name(pngResult));
        }
        if (json) {
            std::cout << statsJson(typeBuf, stats, width, height, xmin, xmax,
                                   ymin, ymax) << "\n";
        } else {
            std::cout << "ok type=" << typeBuf << " true=" << stats.pixels_true
                      << " uncertain=" << stats.pixels_uncertain
                      << " complete=" << stats.complete
                      << " timed_out=" << stats.timed_out
                      << " evals=" << stats.eval_count
                      << " ms=" << stats.time_ms << "\n";
        }
        return 0;
    }
    return 1;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i)
        args.push_back(gq_wide_to_utf8(argv[i]));
    std::vector<char *> ptrs;
    ptrs.reserve(args.size() + 1);
    for (auto &a : args)
        ptrs.push_back(a.data());
    ptrs.push_back(nullptr);
    return runCli(argc, ptrs.data());
}
#else
int main(int argc, char **argv) { return runCli(argc, argv); }
#endif
