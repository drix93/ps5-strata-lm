# Using PS5LM Strata (`PPSA99582`) from Coding Tools

PS5LM Strata's `llama-server` serves three APIs on **port `8081` by default** (and the Remote Pulse web dashboard runs on **port `8082` by default**). Both ports can be changed anytime in **Settings > Network** on the TV or the **Network & Ports** card on the web dashboard (persisted in `/data/PS5LM/settings.json`). This lets your PC coding harnesses offload chat/inference completely off your PC's GPU VRAM:

| API | Path | Used by |
|---|---|---|
| OpenAI Chat Completions | `/v1/chat/completions` | **OpenCode**, **DSH**, aider, Continue |
| OpenAI Responses | `/v1/responses` | codex |
| Anthropic Messages | `/v1/messages` | Claude Code |

Press **Touchpad** on the DualSense (or click `API :8081 / Web :8082` in the `:8082` web dashboard) to see your PS5's exact IP and URLs. Replace `10.0.0.205` below with your console's IP. The server answers with whichever model is currently loaded in the library.

## Which Model for Agents

- **`gemma-4-E4B_q4_0-it` (GPU + disk PLE, `64k q4_0`):** **621.8 tok/s prompt** and **61.56 tok/s decode** (`0.58s` TTFT, `2.53 J/tok`, `7.64 GiB` free VRAM) — fastest TTFT and huge context headroom (`64k`–`128k`).
- **`gemma-4-26B-A4B-it-UD-Q2_K_XL` (100% GPU, `32k q8_0`):** **227.8 tok/s prompt** and **67.32 tok/s decode** (`1.59s` TTFT, `2.69 J/tok`) — bigger 26B MoE brain at near-E4B speed.
- **`gemma-4-26B-A4B-it-qat-UD-Q4_K_XL` (Strata NVMe, `32k q8_0`):** **40.9 tok/s prompt** and **20.76 tok/s decode** (`94.3%` expert hit rate, **`86 W`** avg) — 4-bit QAT quality at lowest console power.
- **`Qwen3.6-35B-A3B UD-IQ2_XXS` (100% GPU, `32k q8_0`):** **183–243 tok/s prompt** and **75.8–77.7 tok/s decode** (`2.27–2.48 J/tok`) — ideal for snappy interactive coding and agentic tool loops.
- **`Qwen3.8-27B UD-Q2_K_XL` (100% GPU, `32k q8_0`):** **72–120 tok/s prompt** and **20.3–20.7 tok/s decode** (`9.71–10.3 J/tok`) — strong dense 27B quality.
- **`Qwen4-35B-A3B UD-IQ2_XS` (Strata NVMe + MTP, `32k q8_0`):** **12.9–24.3 tok/s prompt** and **14.5–20.7 tok/s decode** (`96.1%` expert hit rate, `4.55–5.20 J/tok`) — stronger Qwen 4 reasoning when you can tolerate slower prefill.

Match the harness's `context` limit to the CONTEXT tile on the dashboard (`32768` by default).

## OpenCode

`~/.config/opencode/opencode.json`:

```json
{
  "providers": {
    "ps5-strata": {
      "name": "PS5LM Strata (10.0.0.205)",
      "package": "aisdk:@ai-sdk/openai-compatible",
      "settings": {
        "baseURL": "http://10.0.0.205:8081/v1",
        "apiKey": "ps5"
      },
      "models": {
        "qwen3.6-35b-a3b-ud-iq2_xxs": {
          "name": "Qwen3.6-35B-A3B UD-IQ2_XXS (PS5 Full GPU 32K)",
          "limit": { "context": 32768, "output": 16384 }
        },
        "qwen3.8-27b-ud-q2_k_xl": {
          "name": "Qwen3.8-27B UD-Q2_K_XL (PS5 Full GPU 32K)",
          "limit": { "context": 32768, "output": 16384 }
        },
        "qwen4-35b-a3b-ud-iq2_xs": {
          "name": "Qwen4-35B-A3B UD-IQ2_XS (PS5 32K)",
          "limit": { "context": 32768, "output": 16384 }
        }
      }
    }
  }
}
```

## DSH (`cordis.patch.yml`)

Under `providers:` in `~/.dsh/profiles/desktop/cordis.patch.yml`:

```yaml
      ps5-strata:
        displayName: PS5LM Strata (10.0.0.205)
        api: openai-completions
        baseURL: http://10.0.0.205:8081/v1
        apiKeyEnv: LOCAL_LLAMA_API_KEY
        compat:
          supportsStore: false
          supportsDeveloperRole: false
          supportsReasoningEffort: true
          supportsUsageInStreaming: true
          supportsFinishReason: true
          maxTokensField: max_tokens
          thinkingFormat: openai
          supportsStrictMode: false
          supportsLongCacheRetention: false
        models:
          - id: qwen3.6-35b-a3b-ud-iq2_xxs
            name: Qwen3.6-35B-A3B UD-IQ2_XXS (PS5 Full GPU 32K)
            contextWindow: 32768
            maxTokens: 16384
            input: [text]
            reasoningEfforts:
              off: off
              low: low
              high: high
              xhigh: xhigh
          - id: qwen3.8-27b-ud-q2_k_xl
            name: Qwen3.8-27B UD-Q2_K_XL (PS5 Full GPU 32K)
            contextWindow: 32768
            maxTokens: 16384
            input: [text]
            reasoningEfforts:
              off: off
              low: low
              high: high
              xhigh: xhigh
          - id: qwen4-35b-a3b-ud-iq2_xs
            name: Qwen4-35B-A3B UD-IQ2_XS (PS5 32K)
            contextWindow: 32768
            maxTokens: 16384
            input: [text]
            reasoningEfforts:
              off: off
              low: low
              high: high
              xhigh: xhigh
```

## codex

`~/.codex/config.toml`:

```toml
[model_providers.ps5lm]
name = "PS5LM Strata"
base_url = "http://10.0.0.205:8081/v1"
wire_api = "responses"

[profiles.ps5]
model_provider = "ps5lm"
model = "ps5"
```

## Claude Code

```sh
ANTHROPIC_BASE_URL=http://10.0.0.205:8081 ANTHROPIC_AUTH_TOKEN=ps5 \
ANTHROPIC_MODEL=ps5 ANTHROPIC_SMALL_FAST_MODEL=ps5 \
CLAUDE_CODE_MAX_CONTEXT_TOKENS=32768 claude
```

`patches/0004` folds mid-conversation system messages into the opening system message so Qwen templates accept Claude Code requests cleanly.

## aider

```sh
aider --openai-api-base http://10.0.0.205:8081/v1 --openai-api-key ps5 --model openai/ps5
```
