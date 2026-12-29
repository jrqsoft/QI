#!/usr/bin/env python3
"""
QI — Queiroz Intelligence Interactive Agent Bridge (stdlib-only, zero deps).

Pipeline:
  Prompt -> Layer 0 (qi opcode64 in ns)
         -> Layer 1 (TiozaoDB .tdbl exact CERTA hit in us, or context + ERRADA antipattern retrieval)
         -> Layer 2 (Loyal 6GB via patched llama-server with native tdb_learn tool calling)
         -> Feedback loop: mark CERTA / ERRADA (+ correction) or let the AI record new contexts!
"""

import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request

TOOLS_SCHEMA = [
    {
        "type": "function",
        "function": {
            "name": "tdb_learn",
            "description": (
                "Grava um novo contexto, regra validada ou aprendizado no Banco de Dados "
                "do Tiozao (.tdbl) para consultas futuras em microssegundos."
            ),
            "parameters": {
                "type": "object",
                "properties": {
                    "topic_prompt": {
                        "type": "string",
                        "description": "Pergunta ou gatilho de contexto que deve recuperar este aprendizado.",
                    },
                    "knowledge": {
                        "type": "string",
                        "description": "Conhecimento destilado, regra ou resposta correta a gravar.",
                    },
                },
                "required": ["topic_prompt", "knowledge"],
            },
        },
    }
]


def run_qi(qi_bin: str, args: list[str]) -> str:
    res = subprocess.run([qi_bin] + args, capture_output=True, text=True, check=True)
    return res.stdout


def call_loyal_server(url: str, system_prompt: str, user_prompt: str) -> dict:
    payload = {
        "model": "loyal",
        "messages": [
            {"role": "system", "content": system_prompt},
            {"role": "user", "content": user_prompt},
        ],
        "tools": TOOLS_SCHEMA,
        "temperature": 1.0,
        "top_p": 0.95,
        "top_k": 20,
        "presence_penalty": 1.5,
    }
    req = urllib.request.Request(
        url.rstrip("/") + "/v1/chat/completions",
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=300) as resp:
        return json.loads(resp.read().decode("utf-8"))


def main() -> int:
    ap = argparse.ArgumentParser(description="QI Self-Learning Bridge for Loyal 6GB")
    ap.add_argument("--qi-bin", default=os.path.join(os.path.dirname(__file__), "..", "build", "qi"))
    ap.add_argument("--db", default="qi_memory.tdbl", help="Path to TiozaoDB learning file (.tdbl)")
    ap.add_argument("--server", default="http://127.0.0.1:8080", help="Patched Loyal 6GB llama-server URL")
    args = ap.parse_args()

    print("=== QI — Queiroz Intelligence (TiozaoDB + Loyal 6GB) ===")
    print(f"Memoria: {args.db} | Servidor Loyal 6GB: {args.server}")
    print("Digite seu prompt (ou 'sair').\n")

    while True:
        try:
            prompt = input("tiozao> ").strip()
        except (EOFError, KeyboardInterrupt):
            print("\nAte mais!")
            return 0
        if not prompt or prompt.lower() in ("sair", "exit", "quit"):
            return 0

        # Layer 0 + Layer 1: instant opcode64 lookup in TiozaoDB
        q_out = run_qi(args.qi_bin, ["query", args.db, prompt])
        if q_out.startswith("[HIT EXATO"):
            print(q_out)
            fb = input("  [Enter=manter CERTA | e=marcar ERRADA e corrigir]: ").strip().lower()
            if fb == "e":
                corr = input("  Qual a resposta certa? ").strip()
                run_qi(args.qi_bin, ["learn", args.db, "ERRADA", prompt, "(cache anterior)", corr])
                if corr:
                    run_qi(args.qi_bin, ["learn", args.db, "CERTA", prompt, corr])
            continue

        print(q_out.strip())
        sys_prompt = (
            "Voce e o QI (Queiroz Intelligence), assistente local rodando com TiozaoDB.\n"
            "Use os contextos validados (CERTA/CONTEXTO) e evite rigorosamente os antipadroes (ERRADA) abaixo.\n"
            "Quando descobrir uma nova regra ou contexto importante, chame a ferramenta tdb_learn.\n\n"
            f"Contexto recuperado do Banco do Tiozao:\n{q_out}"
        )

        try:
            data = call_loyal_server(args.server, sys_prompt, prompt)
        except urllib.error.URLError as exc:
            print(f"[QI] Servidor Loyal 6GB offline ({exc}). Inicie via scripts/build_loyal_android.sh.")
            continue

        msg = data["choices"][0]["message"]
        # Handle native AI self-recording via tdb_learn tool call
        for tc in msg.get("tool_calls") or []:
            if tc.get("function", {}).get("name") == "tdb_learn":
                fn_args = json.loads(tc["function"]["arguments"])
                out_l = run_qi(
                    args.qi_bin,
                    ["learn", args.db, "CONTEXTO", fn_args["topic_prompt"], fn_args["knowledge"]],
                )
                print(f"  [IA gravou novo contexto] {out_l.strip()}")

        answer = (msg.get("content") or "").strip()
        print(f"\nQI> {answer}\n")

        fb = input("  Avaliar resposta: [c] CERTA | [e] ERRADA (+ correcao) | [Enter] pular: ").strip().lower()
        if fb == "c":
            print(run_qi(args.qi_bin, ["learn", args.db, "CERTA", prompt, answer]).strip())
        elif fb == "e":
            corr = input("  Correcao (como deveria responder): ").strip()
            print(run_qi(args.qi_bin, ["learn", args.db, "ERRADA", prompt, answer, corr]).strip())
            if corr:
                print(run_qi(args.qi_bin, ["learn", args.db, "CERTA", prompt, corr]).strip())


if __name__ == "__main__":
    raise SystemExit(main())
