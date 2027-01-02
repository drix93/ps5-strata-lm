// SPDX-License-Identifier: GPL-3.0-or-later
#include "model_plan.hpp"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace ps5lm {

namespace {

constexpr double   kGiB                  = 1073741824.0;
constexpr uint64_t kDefaultPleEngramBytes = 11520258240ULL;

// GGUF metadata value types.
enum : uint32_t { U8, I8, U16, I16, U32, I32, F32, BOOL, STRING, ARRAY, U64, I64, F64 };

// A GGUF header from a file, or from memory (the start of a remote file);
// the PS5's libc has no fmemopen.
struct Reader {
    FILE *       f    = nullptr;
    const char * mem  = nullptr;
    size_t       size = 0, pos = 0;
    bool         bad  = false;

    size_t read(void * out, size_t n) {
        if (f) {
            return std::fread(out, 1, n, f);
        }
        const size_t k = pos + n <= size ? n : 0;
        if (k) {
            std::memcpy(out, mem + pos, k);
            pos += k;
        }
        return k;
    }
    template <typename T> T get() {
        T v{};
        if (read(&v, sizeof(v)) != sizeof(v)) {
            bad = true;
        }
        return v;
    }
    std::string str() {
        const uint64_t n = get<uint64_t>();
        if (bad || n > (1u << 24)) {
            bad = true;
            return {};
        }
        std::string s(n, '\0');
        if (n && read(s.data(), n) != n) {
            bad = true;
        }
        return s;
    }
    void skip(uint64_t n) {
        if (f ? std::fseek(f, (long) n, SEEK_CUR) != 0 : pos + n > size) {
            bad = true;
        }
        pos += f ? 0 : n;
    }
};

uint64_t scalar_size(uint32_t t) {
    switch (t) {
        case U8: case I8: case BOOL: return 1;
        case U16: case I16: return 2;
        case U32: case I32: case F32: return 4;
        case U64: case I64: case F64: return 8;
        default: return 0;
    }
}

// A scalar as an integer; 0 for strings and arrays.
uint64_t read_int(Reader & r, uint32_t t) {
    switch (t) {
        case U8: return r.get<uint8_t>();
        case I8: return (uint64_t) r.get<int8_t>();
        case U16: return r.get<uint16_t>();
        case I16: return (uint64_t) r.get<int16_t>();
        case U32: return r.get<uint32_t>();
        case I32: return (uint64_t) r.get<int32_t>();
        case U64: return r.get<uint64_t>();
        case I64: return (uint64_t) r.get<int64_t>();
        case BOOL: return r.get<uint8_t>();
        case F32: return (uint64_t) r.get<float>();
        case F64: return (uint64_t) r.get<double>();
        default: return 0;
    }
}

// ggml_type -> (block_size, bytes_per_block), matching scripts/gguf-experts.py.
bool ggml_type_layout(uint32_t t, uint64_t & bs, uint64_t & bb) {
    switch (t) {
        case 0:  bs = 1;   bb = 4;   return true;  // F32
        case 1:  bs = 1;   bb = 2;   return true;  // F16
        case 2:  bs = 32;  bb = 18;  return true;  // Q4_0
        case 3:  bs = 32;  bb = 20;  return true;  // Q4_1
        case 6:  bs = 32;  bb = 22;  return true;  // Q5_0
        case 7:  bs = 32;  bb = 24;  return true;  // Q5_1
        case 8:  bs = 32;  bb = 34;  return true;  // Q8_0
        case 9:  bs = 32;  bb = 36;  return true;  // Q8_1
        case 10: bs = 256; bb = 84;  return true;  // Q2_K
        case 11: bs = 256; bb = 110; return true;  // Q3_K
        case 12: bs = 256; bb = 144; return true;  // Q4_K
        case 13: bs = 256; bb = 176; return true;  // Q5_K
        case 14: bs = 256; bb = 210; return true;  // Q6_K
        case 15: bs = 256; bb = 292; return true;  // Q8_K
        case 16: bs = 256; bb = 66;  return true;  // IQ2_XXS
        case 17: bs = 256; bb = 74;  return true;  // IQ2_XS
        case 18: bs = 256; bb = 98;  return true;  // IQ3_XXS
        case 19: bs = 256; bb = 50;  return true;  // IQ1_S
        case 20: bs = 32;  bb = 18;  return true;  // IQ4_NL
        case 21: bs = 256; bb = 110; return true;  // IQ3_S
        case 22: bs = 256; bb = 82;  return true;  // IQ2_S
        case 23: bs = 256; bb = 136; return true;  // IQ4_XS
        case 24: bs = 1;   bb = 1;   return true;  // I8
        case 25: bs = 1;   bb = 2;   return true;  // I16
        case 26: bs = 1;   bb = 4;   return true;  // I32
        case 27: bs = 1;   bb = 8;   return true;  // I64
        case 28: bs = 1;   bb = 8;   return true;  // F64
        case 29: bs = 256; bb = 56;  return true;  // IQ1_M
        case 30: bs = 1;   bb = 2;   return true;  // BF16
        case 34: bs = 32;  bb = 10;  return true;  // TQ1_0
        case 35: bs = 256; bb = 66;  return true;  // TQ2_0
        case 39: bs = 32;  bb = 17;  return true;  // MXFP4
        case 40: bs = 64;  bb = 36;  return true;  // NVFP4
        case 41: bs = 128; bb = 18;  return true;  // Q1_0
        case 42: bs = 32;  bb = 10;  return true;  // Q2_0
        case 43: bs = 1;   bb = 1;   return true;  // F8_E4M3
        default: return false;
    }
}

// Matches blk.<il>.ffn_(up|down|gate|gate_up)_(ch|)exps.weight and returns <il>.
bool is_trunk_moe_expert_tensor(const std::string & name, uint32_t n_layer) {
    if (name.rfind("blk.", 0) != 0) {
        return false;
    }
    const char * p = name.c_str() + 4;
    char * end = nullptr;
    const unsigned long bid = std::strtoul(p, &end, 10);
    if (end == p || *end != '.' || bid >= n_layer) {
        return false;
    }
    const char * rest = end + 1;
    return std::strcmp(rest, "ffn_up_exps.weight") == 0 ||
           std::strcmp(rest, "ffn_down_exps.weight") == 0 ||
           std::strcmp(rest, "ffn_gate_exps.weight") == 0 ||
           std::strcmp(rest, "ffn_gate_up_exps.weight") == 0 ||
           std::strcmp(rest, "ffn_up_chexps.weight") == 0 ||
           std::strcmp(rest, "ffn_down_chexps.weight") == 0 ||
           std::strcmp(rest, "ffn_gate_chexps.weight") == 0 ||
           std::strcmp(rest, "ffn_gate_up_chexps.weight") == 0;
}

std::string lower(std::string s) {
    for (auto & c : s) {
        c = (char) std::tolower((unsigned char) c);
    }
    return s;
}

bool file_exists(const std::string & path) {
    struct stat st = {};
    return !path.empty() && stat(path.c_str(), &st) == 0 && st.st_size > 24;
}

std::string model_stem(const std::string & file_name) {
    std::string s = file_name;
    if (s.size() > 5 && lower(s.substr(s.size() - 5)) == ".gguf") {
        s.resize(s.size() - 5);
    }
    const size_t split = s.find("-00001-of-");
    if (split != std::string::npos) {
        s.resize(split);
    }
    return s;
}

}  // namespace

// The vision projector for a model: an "mmproj" .gguf in the same folder.
// With several, the one whose name shares the longest start with the
// model's, once "mmproj" and separators are set aside
// ("mmproj-gemma-4-E4B-f16.gguf" for "gemma-4-E4B_q4_0-it.gguf").
std::string find_mmproj(const std::string & model_path) {
    const size_t slash = model_path.find_last_of('/');
    const std::string dir = slash == std::string::npos ? std::string(".") : model_path.substr(0, slash);
    const auto key = [](std::string n) {
        n = lower(n);
        if (const size_t at = n.find("mmproj"); at != std::string::npos) {
            n.erase(at, 6);
        }
        n.erase(std::remove_if(n.begin(), n.end(), [](char c) { return c == '-' || c == '_' || c == '.'; }), n.end());
        return n;
    };
    const std::string want = key(slash == std::string::npos ? model_path : model_path.substr(slash + 1));
    std::string best;
    size_t      best_len = 0;
    DIR * d = opendir(dir.c_str());
    if (!d) {
        return best;
    }
    while (dirent * e = readdir(d)) {
        const std::string n = e->d_name;
        if (lower(n).find("mmproj") == std::string::npos || n.size() < 6 || lower(n.substr(n.size() - 5)) != ".gguf") {
            continue;
        }
        const std::string k = key(n);
        size_t common = 0;
        while (common < k.size() && common < want.size() && k[common] == want[common]) {
            ++common;
        }
        // At least the family's name in common ("gemma4e4b"), so a lone
        // projector of another model is not paired.
        if (common >= 5 && common > best_len) {
            best = dir + "/" + n;
            best_len = common;
        }
    }
    closedir(d);
    return best;
}

namespace {

// Reads a GGUF header from `f` (and closes it). `file_bytes` is the whole
// file's size when `f` holds only its start; 0 to measure `f`.
ModelInfo parse_model_info(Reader r, const std::string & path, uint64_t file_bytes) {
    FILE * f = r.f;
    ModelInfo m;
    m.path      = path;
    const size_t slash = path.find_last_of('/');
    m.file_name = slash == std::string::npos ? path : path.substr(slash + 1);
    m.name      = m.file_name;

    if (!f && !r.mem) {
        m.error = "cannot open";
        return m;
    }
    if (r.get<uint32_t>() != 0x46554747u) {  // "GGUF"
        if (f) {
            std::fclose(f);
        }
        m.error = "not a GGUF file";
        return m;
    }
    r.get<uint32_t>();  // version
    const uint64_t n_tensors = r.get<uint64_t>();
    const uint64_t n_kv      = r.get<uint64_t>();

    std::map<std::string, uint64_t> ints;  // every scalar, and the largest element of numeric arrays
    std::map<std::string, std::vector<uint64_t>> arrs;
    std::map<std::string, std::string> strs;
    for (uint64_t i = 0; i < n_kv && !r.bad; i++) {
        const std::string key = r.str();
        const uint32_t    t   = r.get<uint32_t>();
        if (t == STRING) {
            strs[key] = r.str();
        } else if (t == ARRAY) {
            const uint32_t et = r.get<uint32_t>();
            const uint64_t n  = r.get<uint64_t>();
            if (et == STRING) {
                for (uint64_t j = 0; j < n && !r.bad; j++) {
                    r.skip(r.get<uint64_t>());
                }
            } else if (n <= 4096) {  // per-layer values, such as head_count_kv and sliding_window_pattern
                uint64_t mx = 0;
                std::vector<uint64_t> vals;
                vals.reserve(static_cast<size_t>(n));
                for (uint64_t j = 0; j < n; j++) {
                    const uint64_t v = read_int(r, et);
                    vals.push_back(v);
                    mx = std::max(mx, v);
                }
                ints[key] = mx;
                arrs[key] = std::move(vals);
            } else {
                r.skip(n * scalar_size(et));  // vocabularies and the like
            }
        } else {
            ints[key] = read_int(r, t);
        }
    }
    if (r.bad) {
        if (f) {
            std::fclose(f);
        }
        m.error = "metadata could not be read";
        return m;
    }

    m.arch = strs["general.architecture"];
    if (!strs["general.name"].empty()) {
        m.name = strs["general.name"];
    }
    auto raw_num = [&](const std::string & k, uint64_t def = 0) {
        auto it = ints.find(k);
        return it == ints.end() ? def : it->second;
    };
    m.split_count = (uint32_t) std::max<uint64_t>(1, raw_num("split.count", 1));
    const std::string a = m.arch + ".";
    auto num = [&](const std::string & k, uint64_t def = 0) {
        auto it = ints.find(a + k);
        return it == ints.end() ? def : it->second;
    };
    m.has_ple = (m.arch == "qwen4exp") || (num("embedding_length_per_layer_input") > 0);
    m.has_mtp = num("nextn_predict_layers") > 0;
    // block_count includes the MTP blocks some files carry (Qwen 3.8's
    // UD-Q2_K_XL has 65); they are not part of the main stack.
    m.n_layer         = (uint32_t) (num("block_count") - num("nextn_predict_layers"));
    const uint64_t n_head = num("attention.head_count");
    m.n_head_kv       = (uint32_t) num("attention.head_count_kv", n_head);
    const uint64_t n_embd = num("embedding_length");
    const uint64_t head_dim = n_head ? n_embd / n_head : 0;
    m.key_length      = (uint32_t) num("attention.key_length", head_dim);
    m.value_length    = (uint32_t) num("attention.value_length", head_dim);
    m.shared_kv_layers = (uint32_t) num("attention.shared_kv_layers", 0);
    m.key_length_swa   = (uint32_t) num("attention.key_length_swa", 0);
    m.value_length_swa = (uint32_t) num("attention.value_length_swa", 0);
    m.indexer_key_length = (uint32_t) num("attention.indexer.key_length");
    m.indexer_kpool      = (uint32_t) num("attention.compress_ratios");
    m.full_attn_every = (uint32_t) std::max<uint64_t>(1, num("full_attention_interval", 1));
    m.loop_count      = (uint32_t) std::max<uint64_t>(1, num("loop.count", 1));
    m.loop_start      = (uint32_t) num("loop.start", 0);
    m.loop_end        = (uint32_t) num("loop.end", 0);
    m.swa_window      = (uint32_t) num("attention.sliding_window", 0);
    if (m.swa_window > 0) {
        auto it_pat = arrs.find(a + "attention.sliding_window_pattern");
        if (it_pat != arrs.end() && it_pat->second.size() >= m.n_layer) {
            const auto & pat = it_pat->second;
            const uint32_t kv_own = m.n_layer > m.shared_kv_layers ? m.n_layer - m.shared_kv_layers : m.n_layer;
            uint32_t n_swa = 0;
            for (uint32_t il = 0; il < kv_own; ++il) {
                if (pat[il] != 0) {
                    ++n_swa;
                }
            }
            if (m.loop_count > 1 && m.loop_end > m.loop_start && m.loop_end <= kv_own) {
                uint32_t core_swa = 0;
                for (uint32_t il = m.loop_start; il < m.loop_end; ++il) {
                    if (pat[il] != 0) {
                        ++core_swa;
                    }
                }
                n_swa += (m.loop_count - 1) * core_swa;
            }
            m.n_swa_layers = n_swa;
            auto it_hkv = arrs.find(a + "attention.head_count_kv");
            if (it_hkv != arrs.end() && it_hkv->second.size() >= kv_own) {
                const auto & hkv_arr = it_hkv->second;
                uint32_t max_full_hkv = 0, max_swa_hkv = 0;
                for (uint32_t il = 0; il < kv_own; ++il) {
                    if (pat[il] != 0) {
                        max_swa_hkv = std::max(max_swa_hkv, (uint32_t) hkv_arr[il]);
                    } else {
                        max_full_hkv = std::max(max_full_hkv, (uint32_t) hkv_arr[il]);
                    }
                }
                if (max_full_hkv > 0) {
                    m.n_head_kv = max_full_hkv;
                }
                if (max_swa_hkv > 0) {
                    m.n_head_kv_swa = max_swa_hkv;
                }
            }
        }
    }
    m.n_ctx_train     = (uint32_t) num("context_length");
    m.n_expert        = (uint32_t) num("expert_count");

    // Parse tensor descriptors right after the KV metadata so we know the exact
    // split between resident weights, trunk MoE experts, and any inline PLE table.
    uint64_t res_bytes = 0, exp_bytes = 0, ple_bytes = 0;
    bool types_ok = n_tensors > 0 && n_tensors <= 100000;
    for (uint64_t i = 0; i < n_tensors && !r.bad && types_ok; ++i) {
        const std::string tname = r.str();
        const uint32_t nd = r.get<uint32_t>();
        if (nd > 8) {
            r.bad = true;
            break;
        }
        uint64_t ne = 1;
        for (uint32_t d = 0; d < nd; ++d) {
            ne *= r.get<uint64_t>();
        }
        const uint32_t ty = r.get<uint32_t>();
        r.get<uint64_t>();  // tensor offset
        if (r.bad) {
            break;
        }
        uint64_t bs = 1, bb = 0;
        if (!ggml_type_layout(ty, bs, bb)) {
            types_ok = false;
            break;
        }
        const uint64_t bytes = (ne / bs) * bb;
        if (tname == "per_layer_token_embd.weight") {
            ple_bytes += bytes;
        } else if (m.n_expert > 0 && is_trunk_moe_expert_tensor(tname, m.n_layer)) {
            exp_bytes += bytes;
        } else {
            res_bytes += bytes;
        }
    }

    if (f) {
        std::fseek(f, 0, SEEK_END);
    }
    m.file_bytes = file_bytes ? file_bytes : f ? (uint64_t) std::ftell(f) : r.size;
    if (f) {
        std::fclose(f);
    }

    if (!r.bad && types_ok && (res_bytes + exp_bytes + ple_bytes) > 0) {
        m.parsed_tensors     = true;
        m.resident_bytes     = res_bytes;
        m.trunk_expert_bytes = exp_bytes;
        m.ple_bytes          = ple_bytes;
    } else {
        // Fallback when a remote header snippet cuts off inside the tensor table
        // or carries an unknown tensor type.
        uint64_t est = m.file_bytes;
        if (m.has_ple && m.split_count <= 1 && est > kDefaultPleEngramBytes) {
            est -= kDefaultPleEngramBytes;
            m.ple_bytes = kDefaultPleEngramBytes;
        }
        if (m.n_expert >= 8) {
            m.trunk_expert_bytes = (uint64_t) (est * 0.85);
            m.resident_bytes     = est - m.trunk_expert_bytes;
        } else {
            m.resident_bytes     = est;
            m.trunk_expert_bytes = 0;
        }
    }

    // Recurrent layers (Gated DeltaNet, Mamba): a fixed f32 state each,
    // the recurrent matrix plus the convolution window.
    const uint64_t inner = num("ssm.inner_size"), state = num("ssm.state_size");
    if (inner && state) {
        const uint64_t groups = num("ssm.group_count", 1), conv = num("ssm.conv_kernel", 4);
        const uint64_t n_rec  = m.n_layer - m.n_kv_layers();
        m.state_bytes = n_rec * (inner * state + (conv - 1) * (inner + 2 * groups * state)) * 4;
    } else if (const uint64_t l_cache = num("shortconv.l_cache"); l_cache > 1) {
        // Short-convolution state (e.g. inkling2_loop): K, V, attention output, and FFN output.
        const uint64_t n_channels = 2 * (uint64_t) m.n_head_kv * m.key_length + 2 * n_embd;
        m.state_bytes = (uint64_t) m.n_logical_layers() * n_channels * (l_cache - 1) * 4;
    }
    m.ok = m.n_layer > 0;
    if (!m.ok) {
        m.error = "no layer count for architecture '" + m.arch + "'";
    }
    return m;
}

}  // namespace

ModelInfo read_model_info(const std::string & path) {
    Reader r;
    r.f = std::fopen(path.c_str(), "rb");
    ModelInfo m = parse_model_info(r, path, 0);
    m.mmproj = find_mmproj(path);
    if (!m.mmproj.empty()) {
        struct stat st = {};
        m.mmproj_bytes = stat(m.mmproj.c_str(), &st) == 0 ? (uint64_t) st.st_size : 0;
    }
    if (m.n_expert >= 8) {
        const size_t slash = path.find_last_of('/');
        const std::string dir = slash == std::string::npos ? std::string(".") : path.substr(0, slash);
        const std::string stem = model_stem(m.file_name);
        const std::string ps5_prof = "/data/PS5LM/profiles/" + stem + ".strp";
        m.expert_profile_save = ps5_prof;
        std::vector<std::string> candidates = { ps5_prof };
        if (m.arch == "qwen4exp") {
            candidates.push_back(dir + "/expert-profile-learned.bin");
        }
        candidates.push_back(dir + "/" + stem + ".strp");
        for (const auto & c : candidates) {
            if (file_exists(c)) {
                m.expert_profile_load = c;
                break;
            }
        }
    }
    return m;
}

ModelInfo read_model_header(const std::string & name, const std::string & head, uint64_t file_bytes) {
    Reader r;
    r.mem  = head.data();
    r.size = head.size();
    return parse_model_info(r, name, file_bytes);
}

double kv_bytes_per_token(const ModelInfo & m, const std::string & type) {
    const double per_elem = type == "f16" ? 2.0 : type == "q8_0" ? 34.0 / 32 : 18.0 / 32;  // q4_0
    const double attn_dim = (double) m.n_head_kv * (m.key_length + m.value_length);
    const double idx_dim  = (double) m.indexer_key_length * (m.indexer_kpool > 0 ? 2.0 : 1.0);
    return (double) m.n_kv_layers() * (attn_dim + idx_dim) * per_elem;
}

namespace {

double kv_gib_for_ctx(const ModelInfo & m, const std::string & type, uint32_t ctx, double kv_layer_scale) {
    const double full_bytes = kv_bytes_per_token(m, type) * kv_layer_scale * ctx;
    double swa_bytes = 0.0;
    if (m.n_swa_layers > 0 && m.swa_window > 0) {
        const double per_elem = type == "f16" ? 2.0 : type == "q8_0" ? 34.0 / 32 : 18.0 / 32;
        const uint32_t hkv = m.n_head_kv_swa ? m.n_head_kv_swa : m.n_head_kv;
        const uint32_t kl  = m.key_length_swa ? m.key_length_swa : m.key_length;
        const uint32_t vl  = m.value_length_swa ? m.value_length_swa : m.value_length;
        const double attn_dim = (double) hkv * (kl + vl);
        const double swa_tok  = (double) std::min<uint32_t>(ctx, m.swa_window + 256);
        swa_bytes = (double) m.n_swa_layers * attn_dim * per_elem * swa_tok;
    }
    return (full_bytes + swa_bytes) / kGiB;
}

}  // namespace

// Sampling as each model's authors recommend it. Settings the planner works
// out (context, cache type) are not here.
const std::vector<Preset> & presets() {
    static const std::vector<Preset> table = {
        // Before qwen3.8, which it is built on: Prism's sampling from the model card.
        { "bonsai", "Ternary Bonsai 2", "Qwen 3.8 27B in ternary weights; Q2_0 from scripts/pq2-to-q2_0.py",
          { "--temp", "1.0", "--top-p", "0.95", "--top-k", "20", "--min-p", "0.05" } },
        { "qwen4", "Qwen 4", "35B-A3B MoE + NVMe Engram + Strata expert cache with MTP",
          { "--temp", "1.0", "--top-p", "0.95", "--top-k", "20", "--min-p", "0", "--repeat-penalty", "1.0" } },
        { "inkling", "Inkling 2", "Looped MoE + shortconv; Strata NVMe expert cache",
          { "--temp", "0.7", "--top-p", "0.95", "--top-k", "40" } },
        { "qwen3.8", "Qwen 3.8", "27B hybrid Gated DeltaNet; UD-Q2_K_XL holds 64k context on the GPU",
          { "--temp", "0.6", "--top-p", "0.95", "--top-k", "20", "--min-p", "0" } },
        { "qwen3.6", "Qwen 3.6", "MoE 35B-A3B or dense 27B; the MoE decodes fastest",
          { "--temp", "0.6", "--top-p", "0.95", "--top-k", "20", "--min-p", "0" } },
        { "qwen3.5", "Qwen 3.5", "hybrid like 3.8; 9B at Q4_K_M leaves room for long context",
          { "--temp", "0.6", "--top-p", "0.95", "--top-k", "20", "--min-p", "0" } },
        { "ornith", "Ornith 1.5", "Qwen 3.5 based 9B",
          { "--temp", "0.6", "--top-p", "0.95", "--top-k", "20", "--min-p", "0" } },
        { "gemma", "Gemma 4", "26B-A4B QAT via Strata NVMe, E4B at Q4_0-Q8_0",
          { "--temp", "1.0", "--top-p", "0.95", "--top-k", "64" } },
        { "gpt-oss", "gpt-oss", "20B MoE, 3.6B active; MXFP4 is its only size, so context stays short",
          { "--temp", "1.0", "--top-p", "1.0" }, 16384 },
        { "granite", "Granite 4.2", "3B and 8B, fast and plain",
          { "--temp", "0.0" } },
        { "nemotron", "Nemotron 3 Nano", "hybrid Mamba, 1M context trained",
          { "--temp", "0.6", "--top-p", "0.95" } },
        { "mistral", "Mistral", "7B v0.3 and the Small line",
          { "--temp", "0.15" } },
        { "llama", "Llama 3", "8B fits at any 4-bit quant",
          { "--temp", "0.6", "--top-p", "0.9" } },
    };
    return table;
}

const Preset * find_preset(const ModelInfo & m) {
    const std::string hay = lower(m.file_name + " " + m.name + " " + m.arch);
    for (const auto & p : presets()) {
        if (hay.find(p.match) != std::string::npos) {
            return &p;
        }
    }
    return nullptr;
}

Plan plan_model(const ModelInfo & m, double budget_gib, uint32_t ctx_cap, const char * kv_force, uint16_t api_port) {
    Plan p;
    const Preset * preset = find_preset(m);
    if (preset && preset->max_ctx) {
        ctx_cap = std::min(ctx_cap, preset->max_ctx);
    }
    if (m.n_ctx_train) {
        ctx_cap = std::min(ctx_cap, m.n_ctx_train);
    }

    // Full resident weight size (excluding any lazy PLE/Engram table).
    uint64_t full_bytes = 0;
    if (m.parsed_tensors) {
        full_bytes = m.resident_bytes + m.trunk_expert_bytes;
    } else if (m.resident_bytes + m.trunk_expert_bytes > 0) {
        full_bytes = m.resident_bytes + m.trunk_expert_bytes;
    } else {
        full_bytes = m.file_bytes;
        if (m.has_ple && m.split_count <= 1 && full_bytes > kDefaultPleEngramBytes) {
            full_bytes -= kDefaultPleEngramBytes;
        }
    }

    const bool is_looped = (m.loop_count > 1) || (m.arch == "inkling2_loop");
    p.weights_gib = (full_bytes + m.mmproj_bytes) / kGiB;
    p.state_gib   = m.state_bytes / kGiB;
    // Compute buffers and the CPU side (the title heap shares the pool), plus
    // one prompt checkpoint of the recurrent state. Calibrated on the console:
    // Qwen3.8-27B UD-Q2_K_XL at 64k with a q4_0 cache ran with 11.38 GiB free.
    p.reserve_gib = 0.75 + p.state_gib + (is_looped ? 0.50 : 0.0) + (m.has_ple ? 0.05 : 0.0) + (m.mmproj.empty() ? 0.0 : 0.25);

    // Built-in MTP adds one attention draft layer sharing the same KV type.
    const double kv_layer_scale = (m.has_mtp && m.n_kv_layers() > 0)
        ? (m.n_kv_layers() + 1.0) / m.n_kv_layers()
        : 1.0;

    static const uint32_t ctxs[]  = { 131072, 65536, 32768, 16384, 8192, 4096 };
    static const char *   types[] = { "f16", "q8_0", "q4_0" };

    // Path 1: full resident fit on the GPU (fastest, zero SSD expert traffic).
    // Built-in draft-mtp allocates an extra draft context + compute buffer
    // (~0.65 GiB CPU heap + ~0.17 GiB Vulkan on Qwen3.8-27B), so only enable it
    // on Path 1 when the full +0.90 GiB reserve and draft KV layer fit.
    constexpr double kPath1MtpReserveGib = 0.90;
    for (uint32_t ctx : ctxs) {
        if (ctx > ctx_cap) {
            continue;
        }
        for (const char * t : types) {
            if (kv_force && std::strcmp(t, kv_force) != 0) {
                continue;
            }
            if (!kv_force && std::strcmp(t, "f16") == 0 && ctx > 8192) {
                continue;
            }
            const double base_kv    = kv_gib_for_ctx(m, t, ctx, 1.0);
            const double base_total = p.weights_gib + base_kv + p.state_gib + p.reserve_gib;
            if (base_total <= budget_gib) {
                p.fits    = true;
                p.ctx     = ctx;
                p.kv_type = t;
                const double mtp_kv    = kv_gib_for_ctx(m, t, ctx, kv_layer_scale);
                const double mtp_total = p.weights_gib + mtp_kv + p.state_gib + p.reserve_gib + kPath1MtpReserveGib;
                if (m.has_mtp && mtp_total <= budget_gib) {
                    p.use_mtp      = true;
                    p.kv_gib       = mtp_kv;
                    p.reserve_gib += kPath1MtpReserveGib;
                    p.total_gib    = mtp_total;
                } else {
                    p.use_mtp   = false;
                    p.kv_gib    = base_kv;
                    p.total_gib = base_total;
                }
                break;
            }
        }
        if (p.fits) {
            break;
        }
    }

    // Path 2: Strata NVMe MoE cache for oversized MoE models.
    // Keeps resident trunk + MTP on GPU and streams cold routed experts via
    // single-thread O_DIRECT pread into a pooled GDDR6 ClassLRU+CRF expert cache.
    if (!p.fits && m.n_expert >= 8 && m.trunk_expert_bytes > 0) {
        const double base_weights_gib = (m.resident_bytes + m.mmproj_bytes) / kGiB;
        const double strata_reserve   = 1.65 + p.state_gib
            + (is_looped ? 0.65 : 0.0)
            + (m.has_mtp ? 0.25 : 0.0)
            + (m.has_ple ? 0.05 : 0.0)
            + (m.mmproj.empty() ? 0.0 : 0.25);
        const double trunk_exp_gib    = m.trunk_expert_bytes / kGiB;
        const double min_cache_gib    = std::min(trunk_exp_gib, 1.0);

        for (uint32_t ctx : ctxs) {
            if (ctx > ctx_cap) {
                continue;
            }
            for (const char * t : types) {
                if (kv_force && std::strcmp(t, kv_force) != 0) {
                    continue;
                }
                // Preserve GPU expert slots: skip f16 KV unless explicitly forced.
                if (!kv_force && std::strcmp(t, "f16") == 0) {
                    continue;
                }
                const double kv = kv_gib_for_ctx(m, t, ctx, kv_layer_scale);
                // Keep long-context KV from starving the GPU expert cache on non-hybrid MoEs.
                if (!kv_force && ctx > 16384 && kv > 1.0) {
                    continue;
                }
                double cache_gib = budget_gib - base_weights_gib - kv - p.state_gib - strata_reserve;
                if (cache_gib >= min_cache_gib) {
                    cache_gib       = std::min(cache_gib, trunk_exp_gib + 0.125);
                    p.fits          = true;
                    p.strata_moe    = true;
                    p.use_mtp       = m.has_mtp;
                    p.ctx           = ctx;
                    p.kv_type       = t;
                    p.weights_gib   = base_weights_gib;
                    p.reserve_gib   = strata_reserve;
                    p.kv_gib        = kv;
                    p.moe_cache_gib = cache_gib;
                    p.moe_cache_pct = trunk_exp_gib > 0.0 ? std::min(100.0, 100.0 * cache_gib / trunk_exp_gib) : 0.0;
                    p.total_gib     = base_weights_gib + cache_gib + kv + p.state_gib + strata_reserve;
                    break;
                }
            }
            if (p.fits) {
                break;
            }
        }
    }

    char why[192];
    if (!p.fits) {
        p.total_gib = p.weights_gib + p.state_gib + p.reserve_gib;
        std::snprintf(why, sizeof(why), "needs %.1f GiB with a 4k context; %.1f GiB is free", p.total_gib, budget_gib);
        p.why = why;
        return p;
    }

    if (p.strata_moe) {
        std::snprintf(why, sizeof(why), "Strata NVMe: %uk %s, %.1f GiB cache (%.0f%% experts)%s",
                      p.ctx / 1024, p.kv_type.c_str(), p.moe_cache_gib, p.moe_cache_pct,
                      m.mmproj.empty() ? "" : ", images");
        p.why = why;

        const uint32_t cache_mib = (uint32_t) (p.moe_cache_gib * 1024.0);
        p.args = {
            "-m", m.path, "-ngl", "999", "-fit", "off", "-lm", "none",
            "--disk-moe", "--moe-cache-mib", std::to_string(cache_mib), "--moe-cache-cpu-share", "0",
        };
        if (m.has_ple) {
            p.args.insert(p.args.end(), { "--lazy-mode", "on" });
        }
        p.args.insert(p.args.end(), {
            "-c", std::to_string(p.ctx), "-fa", "on", "-ctk", p.kv_type, "-ctv", p.kv_type,
            "-b", "256", "-ub", "32", "-np", "1",
            "-ctxcp", "1", "-cram", "0",
            "--host", "0.0.0.0", "--port", std::to_string(api_port) });
        if (!m.expert_profile_load.empty()) {
            p.args.insert(p.args.end(), { "--moe-cache-profile", m.expert_profile_load });
        }
        if (!m.expert_profile_save.empty()) {
            p.args.insert(p.args.end(), { "--moe-cache-profile-save", m.expert_profile_save });
        }
    } else {
        std::snprintf(why, sizeof(why), "%uk context, %s cache%s: %.1f of %.1f GiB", p.ctx / 1024, p.kv_type.c_str(),
                      m.mmproj.empty() ? "" : ", images", p.total_gib, budget_gib);
        p.why = why;

        // Always avoid mmap on PS5: disk-backed lazy pread handles Qwen4 Engram with zero RAM bloat.
        p.args = { "-m", m.path, "-ngl", "999", "-fit", "off", "-lm", "none" };
        if (m.has_ple) {
            p.args.insert(p.args.end(), { "--lazy-mode", "on" });
        }
        p.args.insert(p.args.end(), {
            "-c", std::to_string(p.ctx), "-fa", "on", "-ctk", p.kv_type, "-ctv", p.kv_type,
            "-b", "256", "-ub", "64", "-np", "1",
            "-ctxcp", "1", "-cram", "0",
            "--host", "0.0.0.0", "--port", std::to_string(api_port) });
    }

    if (p.use_mtp) {
        p.args.insert(p.args.end(), {
            "--spec-type", "draft-mtp", "--spec-draft-n-max", "3",
            "-ctkd", p.kv_type, "-ctvd", p.kv_type });
    }
    if (!m.mmproj.empty()) {
        p.args.insert(p.args.end(), { "--mmproj", m.mmproj });
    }
    if (preset) {
        p.args.insert(p.args.end(), preset->args.begin(), preset->args.end());
    }
    return p;
}

std::vector<Plan> plan_model_contexts(const ModelInfo & m, double budget_gib, const char * kv_force,
                                      uint16_t api_port) {
    std::vector<Plan> out;
    if (!m.ok) {
        return out;
    }
    static const uint32_t kTiers[] = { 4096, 8192, 16384, 32768, 65536, 131072 };
    for (uint32_t tier : kTiers) {
        Plan p = plan_model(m, budget_gib, tier, kv_force, api_port);
        if (p.fits && p.ctx == tier) {
            out.push_back(std::move(p));
        }
    }
    return out;
}

std::vector<std::string> find_models(const std::vector<std::string> & dirs) {
    std::vector<std::string> out;
    for (const auto & d : dirs) {
        DIR * dir = opendir(d.c_str());
        if (!dir) {
            continue;
        }
        while (dirent * e = readdir(dir)) {
            const std::string n = e->d_name;
            if (n.size() < 6 || lower(n.substr(n.size() - 5)) != ".gguf" || n[0] == '.') {
                continue;
            }
            // Split models: only the first part, which llama.cpp opens.
            const auto split = n.find("-of-");
            if (split != std::string::npos && n.find("-00001-of-") == std::string::npos) {
                continue;
            }
            // Vision projectors are not models on their own.
            if (lower(n).find("mmproj") != std::string::npos) {
                continue;
            }
            out.push_back(d + "/" + n);
        }
        closedir(dir);
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace ps5lm
