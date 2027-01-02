// Model plans for the PS5LM Strata app: what is in a GGUF, and the
// llama-server arguments that fit it on the console's GPU.
//
// A plan parses the GGUF header (and tensor descriptors when available) to
// split resident weights from routed trunk MoE experts and lazy PLE/Engram
// tables. Models that fit in GDDR6 run resident; larger MoE models activate
// Strata NVMe streaming (--disk-moe + --moe-cache-mib + pread Engram).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ps5lm {

struct ModelInfo {
    std::string path;
    std::string file_name;
    std::string name;   // general.name, or the file name
    std::string arch;   // general.architecture
    uint64_t    file_bytes         = 0;
    uint64_t    resident_bytes     = 0;  // non-expert trunk + MTP + embeddings/output
    uint64_t    trunk_expert_bytes = 0;  // blk.<il>.ffn_*_exps.weight where il < n_layer
    uint64_t    ple_bytes          = 0;  // per_layer_token_embd.weight if present in this file
    bool        parsed_tensors     = false;
    uint32_t    n_layer            = 0;
    uint32_t    n_head_kv          = 0;
    uint32_t    n_head_kv_swa      = 0;   // SWA-layer KV head count (0 => use n_head_kv)
    uint32_t    key_length         = 0;   // per KV head
    uint32_t    value_length       = 0;
    uint32_t    key_length_swa     = 0;   // SWA-layer key head dim (0 => use key_length)
    uint32_t    value_length_swa   = 0;   // SWA-layer value head dim (0 => use value_length)
    uint32_t    shared_kv_layers   = 0;   // trailing layers sharing earlier KV caches (e.g. Gemma 4 E4B)
    uint32_t    indexer_key_length = 0;   // QSA/DSA indexer key dim (0 if absent)
    uint32_t    indexer_kpool      = 0;   // nonzero when indexer pools keys (stores raw | pooled = 2x)
    uint32_t    full_attn_every    = 1;   // 1: every layer is attention
    uint32_t    n_swa_layers       = 0;   // sliding-window attention layers (allocate swa_window KV, not full ctx)
    uint32_t    swa_window         = 0;   // attention.sliding_window (0 if none)
    uint32_t    loop_count         = 1;   // loop.count (>1 for looped architectures like inkling2_loop)
    uint32_t    loop_start         = 0;
    uint32_t    loop_end           = 0;
    uint32_t    n_ctx_train        = 0;
    uint32_t    n_expert           = 0;   // 0: dense
    uint64_t    state_bytes        = 0;   // recurrent state, all layers (f32)
    bool        has_ple            = false;  // Per-Layer Embedding / Engram table (e.g. Qwen4)
    bool        has_mtp            = false;  // built-in Multi-Token Prediction draft head
    uint32_t    split_count        = 1;      // split.count GGUF key (1 for single-file GGUFs)
    std::string expert_profile_load;         // optional STRP v1 profile to pre-warm cache
    std::string expert_profile_save;         // optional STRP v1 profile output path
    std::string mmproj;                      // a vision projector beside the model, or empty
    uint64_t    mmproj_bytes       = 0;
    bool        ok                 = false;
    std::string error;

    uint32_t n_logical_layers() const {
        return n_layer + (loop_count > 1 && loop_end > loop_start ? (loop_count - 1) * (loop_end - loop_start) : 0);
    }
    uint32_t n_kv_layers() const {
        const uint32_t logical = n_logical_layers();
        const uint32_t owned   = logical > shared_kv_layers ? logical - shared_kv_layers : 0;
        if (n_swa_layers > 0) {
            return owned > n_swa_layers ? owned - n_swa_layers : 0;
        }
        return full_attn_every > 1 ? owned / full_attn_every : owned;
    }
};

// Reads the metadata of a GGUF file (not its tensors).
// The same from the first bytes of a GGUF file (a range request to a model
// host), with the whole file's size: enough to plan before downloading.
// Fetch enough to hold the metadata (16 MiB covers large vocabularies).
ModelInfo read_model_header(const std::string & name, const std::string & head, uint64_t file_bytes);

// The vision projector ("mmproj") beside a model, or empty.
std::string find_mmproj(const std::string & model_path);

ModelInfo read_model_info(const std::string & path);

// Bytes of KV cache per token of context, for a cache type ("f16", "q8_0", "q4_0").
double kv_bytes_per_token(const ModelInfo & m, const std::string & type);

struct Preset {
    const char * match;      // case-insensitive substring of the file or model name
    const char * label;      // what the UI calls it
    const char * note;       // one line about it on a PS5
    std::vector<std::string> args;   // sampling and template arguments
    uint32_t     max_ctx = 0;        // 0: the planner decides
};

const std::vector<Preset> & presets();
const Preset * find_preset(const ModelInfo & m);

struct Plan {
    bool        fits          = false;
    bool        strata_moe    = false;  // true when trunk MoE experts stream from NVMe (--disk-moe)
    bool        use_mtp       = false;  // true when --spec-type draft-mtp fits in budget
    uint32_t    ctx           = 0;
    std::string kv_type;      // cache type for K and V
    double      weights_gib   = 0;
    double      moe_cache_gib = 0;      // GPU expert cache size (when strata_moe is true)
    double      moe_cache_pct = 0;      // % of trunk routed experts held in GPU cache
    double      kv_gib        = 0;
    double      state_gib     = 0;
    double      reserve_gib   = 0;      // compute buffers and the CPU side
    double      total_gib     = 0;
    std::string why;          // one line for the UI
    std::vector<std::string> args;  // full llama-server arguments
};

// budget_gib: device memory free before loading (the app reads it from ggml).
// kv_force: one cache type ("f16", "q8_0", "q4_0") instead of the best that fits.
Plan plan_model(const ModelInfo & m, double budget_gib, uint32_t ctx_cap = 65536, const char * kv_force = nullptr,
                uint16_t api_port = 8081);

// Returns all distinct fitting context tiers for `m` under `budget_gib` in
// ascending order (4096, 8192, 16384, 32768, 65536, 131072), keeping only
// tiers where plan_model() fits at that exact ctx.
std::vector<Plan> plan_model_contexts(const ModelInfo & m, double budget_gib, const char * kv_force = nullptr,
                                      uint16_t api_port = 8081);

// Every .gguf in the given folders (not recursive), sorted by name. Split
// files are listed by their first part only.
std::vector<std::string> find_models(const std::vector<std::string> & dirs);

}  // namespace ps5lm
