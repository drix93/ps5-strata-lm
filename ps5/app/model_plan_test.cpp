// Host check for model_plan.cpp (synthetic GGUF + tensor-table + planner checks,
// plus optional checks against real GGUF files in a folder):
//   c++ -std=c++17 -O1 ps5/app/model_plan_test.cpp ps5/app/model_plan.cpp -o build/model_plan_test
//   build/model_plan_test [models_dir]
// Uses the budget the console reported (11.38 GiB free).
// SPDX-License-Identifier: GPL-3.0-or-later
#include "model_plan.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

bool has_arg_pair(const std::vector<std::string> & args, const std::string & a, const std::string & b) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == a && args[i + 1] == b) {
            return true;
        }
    }
    return false;
}

bool has_arg(const std::vector<std::string> & args, const std::string & a) {
    return std::find(args.begin(), args.end(), a) != args.end();
}

void push_u32(std::string & buf, uint32_t v) {
    buf.append(reinterpret_cast<const char *>(&v), sizeof(v));
}

void push_u64(std::string & buf, uint64_t v) {
    buf.append(reinterpret_cast<const char *>(&v), sizeof(v));
}

void push_str(std::string & buf, const std::string & s) {
    push_u64(buf, s.size());
    buf.append(s);
}

void push_kv_str(std::string & buf, const std::string & k, const std::string & v) {
    push_str(buf, k);
    push_u32(buf, 8);  // STRING
    push_str(buf, v);
}

void push_kv_u32(std::string & buf, const std::string & k, uint32_t v) {
    push_str(buf, k);
    push_u32(buf, 4);  // U32
    push_u32(buf, v);
}

void push_kv_u32_arr(std::string & buf, const std::string & k, const std::vector<uint32_t> & vals) {
    push_str(buf, k);
    push_u32(buf, 9);  // ARRAY
    push_u32(buf, 4);  // U32 element type
    push_u64(buf, vals.size());
    for (uint32_t v : vals) {
        push_u32(buf, v);
    }
}

void push_tensor_desc(std::string & buf, const std::string & name, const std::vector<uint64_t> & dims, uint32_t type) {
    push_str(buf, name);
    push_u32(buf, static_cast<uint32_t>(dims.size()));
    for (uint64_t d : dims) {
        push_u64(buf, d);
    }
    push_u32(buf, type);
    push_u64(buf, 0);  // offset
}

std::string build_qwen4_gguf_header(uint32_t split_count, bool with_tensors = false, bool inline_ple = false) {
    std::string h;
    push_u32(h, 0x46554747u);  // "GGUF"
    push_u32(h, 3);            // version
    const uint64_t n_tensors = with_tensors ? (inline_ple ? 4 : 3) : 0;
    push_u64(h, n_tensors);
    const uint64_t n_kv = split_count > 1 ? 15 : 14;
    push_u64(h, n_kv);
    push_kv_str(h, "general.architecture", "qwen4exp");
    push_kv_str(h, "general.name", "Qwen4-35B-A3B");
    push_kv_u32(h, "qwen4exp.block_count", 41);
    push_kv_u32(h, "qwen4exp.nextn_predict_layers", 1);
    push_kv_u32(h, "qwen4exp.attention.head_count", 16);
    push_kv_u32(h, "qwen4exp.attention.head_count_kv", 2);
    push_kv_u32(h, "qwen4exp.attention.key_length", 256);
    push_kv_u32(h, "qwen4exp.attention.value_length", 256);
    push_kv_u32(h, "qwen4exp.attention.indexer.key_length", 128);
    push_kv_u32_arr(h, "qwen4exp.attention.compress_ratios", { 0, 0, 0, 4 });
    push_kv_u32(h, "qwen4exp.full_attention_interval", 4);
    push_kv_u32(h, "qwen4exp.context_length", 1048576);
    push_kv_u32(h, "qwen4exp.embedding_length_per_layer_input", 128);
    push_kv_u32(h, "qwen4exp.expert_count", 256);
    if (split_count > 1) {
        push_kv_u32(h, "split.count", split_count);
    }
    if (with_tensors) {
        // Non-expert resident weights (token_embd placeholder ~2.57 GiB F16)
        push_tensor_desc(h, "token_embd.weight", { 2048, 673710 }, 1);
        // Trunk MoE expert tensor (blk.0): Q4_K ~9.78 GiB
        push_tensor_desc(h, "blk.0.ffn_gate_exps.weight", { 2048, 512, 17800 }, 12);
        // MTP block expert (blk.40 >= n_layer=40): stays resident on GPU!
        push_tensor_desc(h, "blk.40.ffn_down_exps.weight", { 512, 2048, 256 }, 13);
        if (inline_ple) {
            push_tensor_desc(h, "per_layer_token_embd.weight", { 128, 160003584 }, 20);
        }
    }
    return h;
}

void run_synthetic_tests(double budget) {
    constexpr uint64_t kEngramBytes = 11520258240ULL;

    // 1. Qwen4-35B-A3B split UD-IQ1_S (9.66 GiB trunk, fits resident without --disk-moe).
    {
        const uint64_t iq1s_trunk = 10370000000ULL;  // ~9.66 GiB
        const std::string hdr = build_qwen4_gguf_header(2);
        const ps5lm::ModelInfo m = ps5lm::read_model_header("Qwen4-35B-A3B-UD-IQ1_S-00001-of-00002.gguf", hdr, iq1s_trunk);
        assert(m.ok);
        assert(m.arch == "qwen4exp");
        assert(m.n_layer == 40 && m.n_kv_layers() == 10);
        assert(m.indexer_key_length == 128 && m.indexer_kpool == 4);
        assert(m.has_ple && m.has_mtp && m.split_count == 2);
        const ps5lm::Preset * pre = ps5lm::find_preset(m);
        assert(pre && std::string(pre->label) == "Qwen 4");
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && !p.strata_moe && !p.use_mtp);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(!has_arg_pair(p.args, "-lm", "mmap"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
        assert(!has_arg(p.args, "--disk-moe"));
        assert(!has_arg(p.args, "--spec-type"));
    }

    // 2. Qwen4-35B-A3B merged single file (trunk + Engram in one file, fits resident).
    {
        const uint64_t iq1s_merged = 10370000000ULL + kEngramBytes;
        const std::string hdr = build_qwen4_gguf_header(1);
        const ps5lm::ModelInfo m = ps5lm::read_model_header("Qwen4-35B-A3B-UD-IQ1_S-merged.gguf", hdr, iq1s_merged);
        assert(m.ok);
        assert(m.has_ple && m.has_mtp && m.split_count == 1);
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && !p.strata_moe);
        assert(p.weights_gib > 9.5 && p.weights_gib < 9.8);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
    }

    // 3. Qwen4-35B-A3B UD-IQ2_XS with parsed tensor descriptors (~12.11 GiB -> Strata NVMe MoE).
    {
        const std::string hdr = build_qwen4_gguf_header(2, true, false);
        const uint64_t file_sz = 13000000000ULL;
        const ps5lm::ModelInfo m = ps5lm::read_model_header("Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf", hdr, file_sz);
        assert(m.ok && m.parsed_tensors);
        assert(m.indexer_key_length == 128 && m.indexer_kpool == 4);
        assert(m.trunk_expert_bytes > 0 && m.resident_bytes > 0);
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && p.strata_moe);
        assert(p.moe_cache_gib >= 5.5);
        assert(p.moe_cache_pct >= 55.0);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(has_arg(p.args, "--disk-moe"));
        assert(has_arg(p.args, "--moe-cache-mib"));
        assert(has_arg_pair(p.args, "-ub", "32"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
        assert(has_arg_pair(p.args, "--spec-type", "draft-mtp"));
    }

    // 4. Qwen4-35B-A3B UD-Q4_K_XL (23.01 GiB split & 33.74 GiB merged -> Strata NVMe MoE).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.parsed_tensors = true;
        m.file_name = "Qwen4-35B-A3B-UD-Q4_K_XL-00001-of-00002.gguf";
        m.name = "Qwen4-35B-A3B";
        m.arch = "qwen4exp";
        m.n_layer = 40;
        m.n_head_kv = 2;
        m.key_length = m.value_length = 256;
        m.indexer_key_length = 128;
        m.indexer_kpool = 4;
        m.state_bytes = 63ULL << 20;
        m.full_attn_every = 4;
        m.n_expert = 256;
        m.has_ple = true;
        m.has_mtp = true;
        m.split_count = 2;
        m.resident_bytes = static_cast<uint64_t>(2.57 * 1073741824.0);
        m.trunk_expert_bytes = static_cast<uint64_t>(20.44 * 1073741824.0);
        m.file_bytes = m.resident_bytes + m.trunk_expert_bytes;
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && p.strata_moe);
        assert(p.moe_cache_pct > 25.0 && p.moe_cache_pct < 38.0);
        assert(has_arg(p.args, "--disk-moe"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
        assert(has_arg_pair(p.args, "--spec-type", "draft-mtp"));
    }

    // 4b. Real-hardware Qwen4-35B-A3B UD-IQ2_XS 32k regression (budget = 11.59 GiB).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.parsed_tensors = true;
        m.file_name = "Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf";
        m.name = "Qwen4-35B-A3B";
        m.arch = "qwen4exp";
        m.n_layer = 40;
        m.n_head_kv = 2;
        m.key_length = m.value_length = 256;
        m.indexer_key_length = 128;
        m.indexer_kpool = 4;
        m.full_attn_every = 4;
        m.n_expert = 256;
        m.state_bytes = 63ULL << 20;
        m.has_ple = true;
        m.has_mtp = true;
        m.split_count = 2;
        m.resident_bytes = static_cast<uint64_t>(2.612 * 1073741824.0);
        m.trunk_expert_bytes = static_cast<uint64_t>(9.484 * 1073741824.0);
        m.file_bytes = m.resident_bytes + m.trunk_expert_bytes;
        const ps5lm::Plan p = ps5lm::plan_model(m, 11.59, 32768);
        assert(p.fits && p.strata_moe);
        assert(p.kv_gib > 0.44 && p.kv_gib < 0.48);
        assert(p.moe_cache_gib >= 6.2 && p.moe_cache_gib <= 6.8);
    }

    // 4c. Real-hardware Qwen4-35B-A3B UD-IQ2_XS 32k headless regression (budget = 12.00 GiB).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.parsed_tensors = true;
        m.file_name = "Qwen4-35B-A3B-UD-IQ2_XS-00001-of-00002.gguf";
        m.name = "Qwen4-35B-A3B";
        m.arch = "qwen4exp";
        m.n_layer = 40;
        m.n_head_kv = 2;
        m.key_length = m.value_length = 256;
        m.indexer_key_length = 128;
        m.indexer_kpool = 4;
        m.full_attn_every = 4;
        m.n_expert = 256;
        m.state_bytes = 63ULL << 20;
        m.has_ple = true;
        m.has_mtp = true;
        m.split_count = 2;
        m.resident_bytes = static_cast<uint64_t>(2.612 * 1073741824.0);
        m.trunk_expert_bytes = static_cast<uint64_t>(9.484 * 1073741824.0);
        m.file_bytes = m.resident_bytes + m.trunk_expert_bytes;
        const ps5lm::Plan p = ps5lm::plan_model(m, 12.00, 32768);
        assert(p.fits && p.strata_moe);
        assert(p.moe_cache_gib >= 6.7 && p.moe_cache_gib <= 7.1);
    }

    // 5. Qwen3.6-35B-A3B UD-IQ2_XXS (10.02 GiB -> resident, no --disk-moe).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.parsed_tensors = true;
        m.file_name = "Qwen3.6-35B-A3B-UD-IQ2_XXS.gguf";
        m.arch = "qwen35moe";
        m.n_layer = 40;
        m.n_head_kv = 2;
        m.key_length = m.value_length = 256;
        m.full_attn_every = 4;
        m.n_expert = 256;
        m.resident_bytes = static_cast<uint64_t>(1.5 * 1073741824.0);
        m.trunk_expert_bytes = static_cast<uint64_t>(8.52 * 1073741824.0);
        m.file_bytes = m.resident_bytes + m.trunk_expert_bytes;
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && !p.strata_moe);
        assert(!has_arg(p.args, "--disk-moe"));
    }

    // 6. Qwen3.6-35B-A3B UD-Q3_K_XL (15.5 GiB, no PLE, no MTP -> Strata NVMe MoE).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.parsed_tensors = true;
        m.file_name = "Qwen3.6-35B-A3B-UD-Q3_K_XL.gguf";
        m.arch = "qwen35moe";
        m.n_layer = 40;
        m.n_head_kv = 2;
        m.key_length = m.value_length = 256;
        m.full_attn_every = 4;
        m.n_expert = 256;
        m.resident_bytes = static_cast<uint64_t>(2.0 * 1073741824.0);
        m.trunk_expert_bytes = static_cast<uint64_t>(13.5 * 1073741824.0);
        m.file_bytes = m.resident_bytes + m.trunk_expert_bytes;
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && p.strata_moe);
        assert(has_arg(p.args, "--disk-moe"));
        assert(!has_arg(p.args, "--lazy-mode"));
        assert(!has_arg(p.args, "--spec-type"));
    }

    // 7. Qwen3.8-27B UD-Q2_K_XL (9.255 GiB, has_mtp=true): skips MTP on tight 11.59 GiB TV budget.
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.file_name = "Qwen3.8-27B-UD-Q2_K_XL.gguf";
        m.name = "Qwen3.8-27B";
        m.arch = "qwen35";
        m.file_bytes = static_cast<uint64_t>(9.255 * 1073741824.0);
        m.n_layer = 64;
        m.n_head_kv = 4;
        m.key_length = m.value_length = 256;
        m.full_attn_every = 4;
        m.state_bytes = 146ULL << 20;
        m.has_mtp = true;
        m.has_ple = false;
        const ps5lm::Plan p = ps5lm::plan_model(m, 11.59, 32768);
        assert(p.fits && !p.strata_moe && !p.use_mtp);
        assert(p.ctx == 32768 && p.kv_type == "q8_0");
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(!has_arg(p.args, "--lazy-mode"));
        assert(!has_arg(p.args, "--spec-type"));
        const double expected_kv = ps5lm::kv_bytes_per_token(m, p.kv_type) * p.ctx / 1073741824.0;
        assert(p.kv_gib > expected_kv * 0.999 && p.kv_gib < expected_kv * 1.001);
    }

    // 7b. Smaller qwen35 model with MTP (7.5 GiB in 11.59 GiB): enables draft-mtp with +0.90 GiB reserve.
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.file_name = "Qwen3.8-27B-UD-IQ2_XXS.gguf";
        m.name = "Qwen3.8-27B";
        m.arch = "qwen35";
        m.file_bytes = static_cast<uint64_t>(7.5 * 1073741824.0);
        m.n_layer = 64;
        m.n_head_kv = 4;
        m.key_length = m.value_length = 256;
        m.full_attn_every = 4;
        m.state_bytes = 146ULL << 20;
        m.has_mtp = true;
        m.has_ple = false;
        const ps5lm::Plan p = ps5lm::plan_model(m, 11.59, 32768);
        assert(p.fits && !p.strata_moe && p.use_mtp);
        assert(has_arg_pair(p.args, "--spec-type", "draft-mtp"));
        assert(has_arg_pair(p.args, "--spec-draft-n-max", "3"));
        assert(has_arg_pair(p.args, "-ctkd", p.kv_type));
        assert(has_arg_pair(p.args, "-ctvd", p.kv_type));
        const double expected_kv = ps5lm::kv_bytes_per_token(m, p.kv_type) * (17.0 / 16.0) * p.ctx / 1073741824.0;
        assert(p.kv_gib > expected_kv * 0.999 && p.kv_gib < expected_kv * 1.001);
    }

    // 8. Non-MTP, non-PLE model (Gemma 4 E4B).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.file_name = "gemma-4-E4B_q4_0-it.gguf";
        m.name = "Gemma 4 E4B";
        m.arch = "gemma4";
        m.file_bytes = static_cast<uint64_t>(4.8 * 1073741824.0);
        m.n_layer = 32;
        m.n_head_kv = 4;
        m.key_length = m.value_length = 256;
        m.has_mtp = false;
        m.has_ple = false;
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits && !p.strata_moe);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(!has_arg(p.args, "--spec-type"));
        assert(!has_arg(p.args, "--lazy-mode"));
    }

    // 9. Oversized dense model (n_expert == 0) does not fit.
    {
        ps5lm::ModelInfo big;
        big.ok = true;
        big.file_bytes = 20ull << 30;
        big.resident_bytes = big.file_bytes;
        big.n_layer = 32;
        big.n_head_kv = 8;
        big.key_length = big.value_length = 128;
        assert(!ps5lm::plan_model(big, budget).fits);
    }

    // 10. Custom api_port wired into both Path 1 (full GPU) and Path 2 (Strata NVMe).
    {
        ps5lm::ModelInfo m1;
        m1.ok = true;
        m1.file_name = "gemma-4-E4B_q4_0-it.gguf";
        m1.arch = "gemma4";
        m1.file_bytes = static_cast<uint64_t>(4.8 * 1073741824.0);
        m1.n_layer = 32;
        m1.n_head_kv = 4;
        m1.key_length = m1.value_length = 256;
        const ps5lm::Plan p1 = ps5lm::plan_model(m1, budget, 65536, nullptr, 11434);
        assert(p1.fits && !p1.strata_moe);
        assert(has_arg_pair(p1.args, "--port", "11434"));

        ps5lm::ModelInfo m2;
        m2.ok = true;
        m2.parsed_tensors = true;
        m2.file_name = "Qwen3.6-35B-A3B-UD-Q3_K_XL.gguf";
        m2.arch = "qwen35moe";
        m2.n_layer = 40;
        m2.n_head_kv = 2;
        m2.key_length = m2.value_length = 256;
        m2.full_attn_every = 4;
        m2.n_expert = 256;
        m2.resident_bytes = static_cast<uint64_t>(2.0 * 1073741824.0);
        m2.trunk_expert_bytes = static_cast<uint64_t>(13.5 * 1073741824.0);
        m2.file_bytes = m2.resident_bytes + m2.trunk_expert_bytes;
        const ps5lm::Plan p2 = ps5lm::plan_model(m2, budget, 65536, nullptr, 8085);
        assert(p2.fits && p2.strata_moe);
        assert(has_arg_pair(p2.args, "--port", "8085"));
    }

    // 11. Inkling-2-Mini-UD-IQ3_XXS (inkling2_loop, 24 phys -> 48 logical layers, SWA + NVFP4/IQ2/IQ3/IQ4_NL).
    {
        std::string h;
        push_u32(h, 0x46554747u);  // "GGUF"
        push_u32(h, 3);
        const uint64_t n_tensors = 3 + 24 * 2;
        push_u64(h, n_tensors);
        push_u64(h, 17);
        push_kv_str(h, "general.architecture", "inkling2_loop");
        push_kv_str(h, "general.name", "Inkling-2-Mini");
        push_kv_u32(h, "inkling2_loop.block_count", 24);
        push_kv_u32(h, "inkling2_loop.context_length", 1048576);
        push_kv_u32(h, "inkling2_loop.embedding_length", 2304);
        push_kv_u32_arr(h, "inkling2_loop.attention.head_count", std::vector<uint32_t>(24, 24));
        push_kv_u32_arr(h, "inkling2_loop.attention.head_count_kv", std::vector<uint32_t>(24, 8));
        push_kv_u32(h, "inkling2_loop.attention.key_length", 128);
        push_kv_u32(h, "inkling2_loop.attention.value_length", 128);
        push_kv_u32(h, "inkling2_loop.expert_count", 128);
        push_kv_u32(h, "inkling2_loop.expert_used_count", 8);
        push_kv_u32(h, "inkling2_loop.loop.count", 3);
        push_kv_u32(h, "inkling2_loop.loop.start", 6);
        push_kv_u32(h, "inkling2_loop.loop.end", 18);
        push_kv_u32(h, "inkling2_loop.attention.sliding_window", 1024);
        push_kv_u32_arr(h, "inkling2_loop.attention.sliding_window_pattern",
                        { 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0 });
        push_kv_u32(h, "inkling2_loop.shortconv.l_cache", 4);

        push_tensor_desc(h, "output.weight", { 2304, 201024 }, 13);           // Q5_K (~0.30 GiB)
        push_tensor_desc(h, "token_embd.weight", { 2304, 201024 }, 12);       // Q4_K (~0.24 GiB)
        push_tensor_desc(h, "blk.0.attn_q.weight", { 2304, 156000 }, 1);      // F16 (~0.67 GiB attention/conv/loop)
        for (uint32_t il = 0; il < 24; ++il) {
            const uint32_t gu_ty = (il == 0) ? 16 : (il == 4) ? 17 : (il < 9 || il == 12 || il == 18) ? 22 : 18;
            const uint32_t dn_ty = (il >= 20) ? 20 : 40;  // NVFP4 (type 40) on 0..19, IQ4_NL (20) on 20..23
            push_tensor_desc(h, "blk." + std::to_string(il) + ".ffn_gate_up_exps.weight", { 2304, 2304, 128 }, gu_ty);
            push_tensor_desc(h, "blk." + std::to_string(il) + ".ffn_down_exps.weight", { 1152, 2304, 128 }, dn_ty);
        }

        const ps5lm::ModelInfo m = ps5lm::read_model_header("Inkling-2-Mini-UD-IQ3_XXS.gguf", h, 11663310784ULL);
        assert(m.ok && m.parsed_tensors);
        assert(m.arch == "inkling2_loop");
        assert(m.n_layer == 24 && m.n_logical_layers() == 48);
        assert(m.n_swa_layers == 40 && m.n_kv_layers() == 8);
        assert(m.state_bytes > 0);
        const ps5lm::Preset * pre = ps5lm::find_preset(m);
        assert(pre && std::string(pre->label) == "Inkling 2");

        const ps5lm::Plan p = ps5lm::plan_model(m, 11.59, 32768);
        assert(p.fits && p.strata_moe);
        assert(p.ctx == 32768 && p.kv_type == "q8_0");
        assert(p.kv_gib < 0.70);
        assert(p.moe_cache_gib >= 6.8 && p.moe_cache_gib <= 7.7);
        assert(p.reserve_gib >= 2.25);
        assert(has_arg(p.args, "--disk-moe"));

        const auto tiers = ps5lm::plan_model_contexts(m, 11.59);
        auto has_tier = [&](uint32_t c) {
            return std::any_of(tiers.begin(), tiers.end(), [&](const ps5lm::Plan & tp) { return tp.ctx == c; });
        };
        assert(has_tier(4096) && has_tier(8192) && has_tier(16384) && has_tier(32768) && has_tier(65536));
    }

    // 11. Gemma 4 26B-A4B QAT (uniform Q4_0 + fused gate_up_exps, per-layer SWA head counts/dims).
    {
        std::string h;
        push_u32(h, 0x46554747u);
        push_u32(h, 3);
        const uint64_t n_tensors = 2 + 30 * 2;
        push_u64(h, n_tensors);
        push_u64(h, 15);
        push_kv_str(h, "general.architecture", "gemma4");
        push_kv_str(h, "general.name", "gemma-4-26B-A4B-it-qat");
        push_kv_u32(h, "gemma4.block_count", 30);
        push_kv_u32(h, "gemma4.context_length", 262144);
        push_kv_u32(h, "gemma4.embedding_length", 2816);
        push_kv_u32(h, "gemma4.attention.head_count", 16);
        std::vector<uint32_t> hkv, pat;
        for (uint32_t il = 0; il < 30; ++il) {
            const bool swa = ((il + 1) % 6) != 0;
            hkv.push_back(swa ? 8 : 2);
            pat.push_back(swa ? 1 : 0);
        }
        push_kv_u32_arr(h, "gemma4.attention.head_count_kv", hkv);
        push_kv_u32(h, "gemma4.attention.key_length", 512);
        push_kv_u32(h, "gemma4.attention.value_length", 512);
        push_kv_u32(h, "gemma4.attention.key_length_swa", 256);
        push_kv_u32(h, "gemma4.attention.value_length_swa", 256);
        push_kv_u32(h, "gemma4.attention.sliding_window", 1024);
        push_kv_u32_arr(h, "gemma4.attention.sliding_window_pattern", pat);
        push_kv_u32(h, "gemma4.expert_count", 128);
        push_kv_u32(h, "gemma4.expert_used_count", 8);

        // Q4_0 resident (~1.29 GiB) + Q4_0 fused gate_up & down experts (~11.96 GiB).
        push_tensor_desc(h, "token_embd.weight", { 2816, 262144 }, 2);
        push_tensor_desc(h, "blk.0.attn_q.weight", { 2816, 560000 }, 2);
        for (uint32_t il = 0; il < 30; ++il) {
            push_tensor_desc(h, "blk." + std::to_string(il) + ".ffn_gate_up_exps.weight", { 2816, 1408, 128 }, 2);
            push_tensor_desc(h, "blk." + std::to_string(il) + ".ffn_down_exps.weight", { 704, 2816, 128 }, 2);
        }

        const ps5lm::ModelInfo m = ps5lm::read_model_header("gemma-4-26B-A4B-it-qat-UD-Q4_K_XL.gguf", h, 14249047104ULL);
        assert(m.ok && m.parsed_tensors);
        assert(m.arch == "gemma4");
        assert(m.n_swa_layers == 25 && m.n_kv_layers() == 5);
        assert(m.n_head_kv == 2 && m.n_head_kv_swa == 8);
        assert(m.key_length_swa == 256 && m.value_length_swa == 256);

        const ps5lm::Plan p = ps5lm::plan_model(m, 11.55, 32768);
        assert(p.fits && p.strata_moe);
        assert(p.ctx == 32768 && p.kv_type == "q8_0");
        assert(p.kv_gib < 0.50);
        assert(p.moe_cache_gib >= 7.9);
    }

    // 12. Gemma 4 E4B (42 layers, 18 shared KV layers -> 24 owned: 20 SWA / 4 full).
    {
        std::string h;
        push_u32(h, 0x46554747u);
        push_u32(h, 3);
        push_u64(h, 1);
        push_u64(h, 13);
        push_kv_str(h, "general.architecture", "gemma4");
        push_kv_str(h, "general.name", "gemma-4-E4B-it");
        push_kv_u32(h, "gemma4.block_count", 42);
        push_kv_u32(h, "gemma4.attention.shared_kv_layers", 18);
        push_kv_u32(h, "gemma4.context_length", 131072);
        push_kv_u32(h, "gemma4.embedding_length", 2560);
        push_kv_u32(h, "gemma4.attention.head_count", 8);
        push_kv_u32(h, "gemma4.attention.head_count_kv", 2);
        push_kv_u32(h, "gemma4.attention.key_length", 512);
        push_kv_u32(h, "gemma4.attention.value_length", 512);
        push_kv_u32(h, "gemma4.attention.key_length_swa", 256);
        push_kv_u32(h, "gemma4.attention.sliding_window", 512);
        std::vector<uint32_t> pat;
        for (uint32_t il = 0; il < 42; ++il) {
            pat.push_back(((il + 1) % 6) == 0 ? 0 : 1);
        }
        push_kv_u32_arr(h, "gemma4.attention.sliding_window_pattern", pat);
        push_tensor_desc(h, "token_embd.weight", { 2560, 262144 }, 2);

        const ps5lm::ModelInfo m = ps5lm::read_model_header("gemma-4-E4B-it-UD-Q8_K_XL.gguf", h, 8711300000ULL);
        assert(m.ok && m.parsed_tensors);
        assert(m.n_swa_layers == 20 && m.n_kv_layers() == 4);
    }
}

}  // namespace

int main(int argc, char ** argv) {
    const double budget = 11.38;
    run_synthetic_tests(budget);

    if (argc > 1) {
        const std::string dir = argv[1];
        for (const auto & path : ps5lm::find_models({ dir })) {
            const ps5lm::ModelInfo m = ps5lm::read_model_info(path);
            assert(m.ok);
            const ps5lm::Plan p = ps5lm::plan_model(m, budget);
            const ps5lm::Preset * pre = ps5lm::find_preset(m);
            std::printf("%-42s %s L%u exp%u res %.2f exps %.2f ple %.2f | %s | %s\n", m.file_name.c_str(),
                        m.arch.c_str(), m.n_layer, m.n_expert,
                        m.resident_bytes / 1073741824.0, m.trunk_expert_bytes / 1073741824.0, m.ple_bytes / 1073741824.0,
                        p.why.c_str(), pre ? pre->label : "-");
        }
    }

    std::puts("model_plan_test: ok");
}
