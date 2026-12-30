// Host check for model_plan.cpp (synthetic GGUF + planner checks, plus
// optional checks against real GGUF files in a folder):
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

std::string build_qwen4_gguf_header(uint32_t split_count) {
    std::string h;
    push_u32(h, 0x46554747u);  // "GGUF"
    push_u32(h, 3);            // version
    push_u64(h, 0);            // tensor count
    const uint64_t n_kv = split_count > 1 ? 12 : 11;
    push_u64(h, n_kv);
    push_kv_str(h, "general.architecture", "qwen4exp");
    push_kv_str(h, "general.name", "Qwen4-35B-A3B");
    push_kv_u32(h, "qwen4exp.block_count", 41);
    push_kv_u32(h, "qwen4exp.nextn_predict_layers", 1);
    push_kv_u32(h, "qwen4exp.attention.head_count", 16);
    push_kv_u32(h, "qwen4exp.attention.head_count_kv", 2);
    push_kv_u32(h, "qwen4exp.attention.key_length", 256);
    push_kv_u32(h, "qwen4exp.attention.value_length", 256);
    push_kv_u32(h, "qwen4exp.full_attention_interval", 4);
    push_kv_u32(h, "qwen4exp.context_length", 1048576);
    push_kv_u32(h, "qwen4exp.embedding_length_per_layer_input", 128);
    if (split_count > 1) {
        push_kv_u32(h, "split.count", split_count);
    }
    return h;
}

void run_synthetic_tests(double budget) {
    constexpr uint64_t kEngramBytes = 11520258240ULL;

    // 1. Qwen4-35B-A3B split UD-IQ1_S (9.66 GiB trunk, shard 2 holds Engram).
    {
        const uint64_t iq1s_trunk = 10370000000ULL;  // ~9.66 GiB
        const std::string hdr = build_qwen4_gguf_header(2);
        const ps5lm::ModelInfo m = ps5lm::read_model_header("Qwen4-35B-A3B-UD-IQ1_S-00001-of-00002.gguf", hdr, iq1s_trunk);
        assert(m.ok);
        assert(m.arch == "qwen4exp");
        assert(m.n_layer == 40 && m.n_kv_layers() == 10);
        assert(m.has_ple && m.has_mtp && m.split_count == 2);
        const ps5lm::Preset * pre = ps5lm::find_preset(m);
        assert(pre && std::string(pre->label) == "Qwen 4");
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits);
        assert(has_arg_pair(p.args, "-lm", "mmap"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
        assert(!has_arg_pair(p.args, "-lm", "none"));
        assert(has_arg_pair(p.args, "--spec-type", "draft-mtp"));
        assert(has_arg_pair(p.args, "--spec-draft-n-max", "3"));
        assert(has_arg_pair(p.args, "-ctkd", p.kv_type));
        assert(has_arg_pair(p.args, "-ctvd", p.kv_type));
    }

    // 2. Qwen4-35B-A3B merged single file (trunk + Engram in one file).
    {
        const uint64_t iq1s_merged = 10370000000ULL + kEngramBytes;
        const std::string hdr = build_qwen4_gguf_header(1);
        const ps5lm::ModelInfo m = ps5lm::read_model_header("Qwen4-35B-A3B-UD-IQ1_S-merged.gguf", hdr, iq1s_merged);
        assert(m.ok);
        assert(m.has_ple && m.has_mtp && m.split_count == 1);
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits);
        assert(p.weights_gib > 9.5 && p.weights_gib < 9.8);
        assert(has_arg_pair(p.args, "-lm", "mmap"));
        assert(has_arg_pair(p.args, "--lazy-mode", "on"));
    }

    // 3. Qwen3.8-27B (qwen35, has_mtp=true, has_ple=false).
    {
        ps5lm::ModelInfo m;
        m.ok = true;
        m.file_name = "Qwen3.8-27B-UD-Q2_K_XL.gguf";
        m.name = "Qwen3.8-27B";
        m.arch = "qwen35";
        m.file_bytes = static_cast<uint64_t>(9.15 * 1073741824.0);
        m.n_layer = 64;
        m.n_head_kv = 4;
        m.key_length = m.value_length = 256;
        m.full_attn_every = 4;
        m.state_bytes = 155ULL << 20;
        m.has_mtp = true;
        m.has_ple = false;
        const ps5lm::Plan p = ps5lm::plan_model(m, budget);
        assert(p.fits);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(!has_arg(p.args, "--lazy-mode"));
        assert(has_arg_pair(p.args, "--spec-type", "draft-mtp"));
        assert(has_arg_pair(p.args, "--spec-draft-n-max", "3"));
        assert(has_arg_pair(p.args, "-ctkd", p.kv_type));
        assert(has_arg_pair(p.args, "-ctvd", p.kv_type));
        // Draft KV scales KV cache by (16 + 1) / 16.
        const double expected_kv = ps5lm::kv_bytes_per_token(m, p.kv_type) * (17.0 / 16.0) * p.ctx / 1073741824.0;
        assert(p.kv_gib > expected_kv * 0.999 && p.kv_gib < expected_kv * 1.001);
    }

    // 4. Non-MTP, non-PLE model (Gemma 4 E4B).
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
        assert(p.fits);
        assert(has_arg_pair(p.args, "-lm", "none"));
        assert(!has_arg(p.args, "--spec-type"));
        assert(!has_arg(p.args, "--lazy-mode"));
    }

    // 5. Oversized non-PLE model does not fit.
    {
        ps5lm::ModelInfo big;
        big.ok = true;
        big.file_bytes = 20ull << 30;
        big.n_layer = 32;
        big.n_head_kv = 8;
        big.key_length = big.value_length = 128;
        assert(!ps5lm::plan_model(big, budget).fits);
    }
}

}  // namespace

int main(int argc, char ** argv) {
    const double budget = 11.38;
    run_synthetic_tests(budget);

    if (argc > 1) {
        const std::string dir = argv[1];
        bool saw_q2k = false, saw_iq2xxs = false, saw_bonsai = false;
        for (const auto & path : ps5lm::find_models({ dir })) {
            const ps5lm::ModelInfo m = ps5lm::read_model_info(path);
            assert(m.ok);
            const ps5lm::Plan p = ps5lm::plan_model(m, budget);
            const ps5lm::Preset * pre = ps5lm::find_preset(m);
            std::printf("%-34s %s L%u kvL%u kvh%u k%u v%u state %.0f MiB | %s | %s\n", m.file_name.c_str(),
                        m.arch.c_str(), m.n_layer, m.n_kv_layers(), m.n_head_kv, m.key_length, m.value_length,
                        m.state_bytes / 1048576.0, p.why.c_str(), pre ? pre->label : "-");
            if (m.arch == "qwen35") {
                assert(m.n_layer == 64 && m.n_kv_layers() == 16 && m.n_head_kv == 4 && m.key_length == 256);
                assert(kv_bytes_per_token(m, "f16") == 65536.0);
                assert(m.state_bytes > 140.0 * 1048576 && m.state_bytes < 170.0 * 1048576);
                const bool bonsai = std::string(pre ? pre->label : "") == "Ternary Bonsai 2";
                assert(pre && (bonsai || std::string(pre->label) == "Qwen 3.8"));
                if (bonsai) {
                    assert(p.fits && p.ctx == 65536 && p.kv_type == "q8_0");
                    assert(ps5lm::plan_model(m, budget, 262144).ctx >= 131072);
                    saw_bonsai = true;
                }
            }
            if (m.file_name.find("UD-Q2_K_XL") != std::string::npos) {
                assert(p.fits && p.ctx == 65536 && p.kv_type == "q4_0");
                saw_q2k = true;
            }
            if (m.file_name.find("UD-IQ2_XXS") != std::string::npos) {
                assert(p.fits && p.ctx == 65536 && p.kv_type == "q8_0");
                saw_iq2xxs = true;
            }
        }
        assert(saw_q2k && saw_iq2xxs);
        if (!saw_bonsai) std::puts("model_plan_test: no Bonsai file, its check skipped");
    }

    std::puts("model_plan_test: ok");
}
