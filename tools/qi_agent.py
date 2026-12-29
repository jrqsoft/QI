#!/usr/bin/env python3
"""
QI — Queiroz Intelligence Interactive Streaming Agent + Real-Time Audio Hook (stdlib-only).

Pipeline:
  Prompt -> Layer 0 (qi opcode64 in ns)
         -> Layer 1 (TiozaoDB .tdbl exact CERTA hit in us -> immediate audio dispatch!)
         -> Layer 2 (Loyal 6GB via patched llama-server SSE streaming)
         -> Real-Time Audio Hook: as text prints to the screen, each sentence
            (. ! ? \\n) is immediately pushed in parallel to the Tiozao audio engine
            via 16-byte binary FIFO (["QIAU"][len][seq_op64] + UTF-8) or --audio-cmd!
         -> Feedback loop: mark CERTA / ERRADA (+ correction) or native tdb_learn.
"""

import argparse
import json
import os
import queue
import struct
import subprocess
import sys
import threading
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


class AudioDispatcher:
    """Non-blocking background worker feeding sentences straight to the Tiozao audio engine."""

    def __init__(self, audio_fifo: str | None, audio_cmd: str | None):
        self.audio_fifo = audio_fifo or os.environ.get("QI_AUDIO_FIFO") or None
        self.audio_cmd = audio_cmd or os.environ.get("QI_AUDIO_CMD") or None
        self.q: queue.Queue[tuple[str, int] | None] = queue.Queue()
        self.active = bool(self.audio_fifo or self.audio_cmd)
        if self.active:
            t = threading.Thread(target=self._worker, daemon=True)
            t.start()

    def emit(self, sentence: str, seq_op64: int = 0) -> None:
        text = sentence.strip()
        if not text or not self.active:
            return
        self.q.put((text, seq_op64))

    def _worker(self) -> None:
        while True:
            item = self.q.get()
            if item is None:
                return
            text, seq_op64 = item
            raw = text.encode("utf-8")
            if self.audio_fifo:
                try:
                    # Exact 16-byte bare-metal wire header matching qi_audio_hook.h
                    hdr = struct.pack("<4sIQ", b"QIAU", len(raw), seq_op64 & 0xFFFFFFFFFFFFFFFF)
                    with open(self.audio_fifo, "ab", buffering=0) as fp:
                        fp.write(hdr + raw)
                except OSError as exc:
                    sys.stderr.write(f"[QI Audio FIFO warn] {exc}\n")
            if self.audio_cmd:
                try:
                    subprocess.run(self.audio_cmd, input=raw, shell=True, check=False)
                except OSError as exc:
                    sys.stderr.write(f"[QI Audio CMD warn] {exc}\n")


def run_qi(qi_bin: str, args: list[str]) -> str:
    res = subprocess.run([qi_bin] + args, capture_output=True, text=True, check=True)
    return res.stdout


def extract_seq_op64(qi_out: str) -> int:
    for line in qi_out.splitlines():
        if "seq_op64" in line and "0x" in line:
            part = line.split("0x", 1)[1].split()[0]
            try:
                return int(part, 16)
            except ValueError:
                pass
    return 0


def stream_loyal_server(
    url: str,
    system_prompt: str,
    user_prompt: str,
    seq_op64: int,
    audio: AudioDispatcher,
) -> tuple[str, list[dict]]:
    payload = {
        "model": "loyal",
        "stream": True,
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

    full_text: list[str] = []
    sent_buf = ""
    tool_calls_acc: dict[int, dict] = {}

    sys.stdout.write("\nQI> ")
    sys.stdout.flush()

    with urllib.request.urlopen(req, timeout=300) as resp:
        for raw_line in resp:
            line = raw_line.decode("utf-8", errors="replace").strip()
            if not line.startswith("data:"):
                continue
            data_str = line[5:].strip()
            if data_str == "[DONE]":
                break
            try:
                chunk = json.loads(data_str)
            except json.JSONDecodeError:
                continue

            delta = chunk.get("choices", [{}])[0].get("delta", {})

            # Stream text to screen AND fire audio hook on every sentence boundary!
            tok = delta.get("content")
            if tok:
                sys.stdout.write(tok)
                sys.stdout.flush()
                full_text.append(tok)
                sent_buf += tok
                for sep in (".", "!", "?", "\n"):
                    while sep in sent_buf:
                        head, sent_buf = sent_buf.split(sep, 1)
                        audio.emit(head + sep, seq_op64)

            # Accumulate streamed tool_calls (e.g., tdb_learn)
            for tc in delta.get("tool_calls") or []:
                idx = tc.get("index", 0)
                entry = tool_calls_acc.setdefault(
                    idx, {"function": {"name": "", "arguments": ""}}
                )
                fn = tc.get("function") or {}
                if fn.get("name"):
                    entry["function"]["name"] += fn["name"]
                if fn.get("arguments"):
                    entry["function"]["arguments"] += fn["arguments"]

    if sent_buf.strip():
        audio.emit(sent_buf, seq_op64)

    sys.stdout.write("\n\n")
    sys.stdout.flush()
    return "".join(full_text).strip(), list(tool_calls_acc.values())


def main() -> int:
    ap = argparse.ArgumentParser(description="QI Self-Learning Streaming Bridge + Audio Hook")
    ap.add_argument("--qi-bin", default=os.path.join(os.path.dirname(__file__), "..", "build", "qi"))
    ap.add_argument("--db", default="qi_memory.tdbl", help="Path to TiozaoDB learning file (.tdbl)")
    ap.add_argument("--server", default="http://127.0.0.1:8080", help="Patched Loyal 6GB llama-server URL")
    ap.add_argument("--audio-fifo", default=None, help="Binary FIFO/pipe for 16B QIAU header + UTF-8 text")
    ap.add_argument("--audio-cmd", default=None, help="Shell command receiving each sentence on stdin")
    args = ap.parse_args()

    audio = AudioDispatcher(args.audio_fifo, args.audio_cmd)

    print("=== QI — Queiroz Intelligence (TiozaoDB + Loyal 6GB + Audio Hook) ===")
    print(f"Memoria: {args.db} | Servidor: {args.server} | Audio Hook: {'ATIVO' if audio.active else 'standby (use --audio-fifo ou --audio-cmd)'}")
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
        seq_op64 = extract_seq_op64(q_out)
        if q_out.startswith("[HIT EXATO"):
            print(q_out)
            # Also push cached answer to audio hook immediately!
            for line in q_out.splitlines():
                if line.strip().startswith("resposta :"):
                    audio.emit(line.split("resposta :", 1)[1].strip(), seq_op64)
                    break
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
            answer, tool_calls = stream_loyal_server(args.server, sys_prompt, prompt, seq_op64, audio)
        except urllib.error.URLError as exc:
            print(f"\n[QI] Servidor Loyal 6GB offline ({exc}). Inicie via ./run_qi_android.sh serve.")
            continue

        for tc in tool_calls:
            if tc.get("function", {}).get("name") == "tdb_learn":
                try:
                    fn_args = json.loads(tc["function"]["arguments"])
                    out_l = run_qi(
                        args.qi_bin,
                        ["learn", args.db, "CONTEXTO", fn_args["topic_prompt"], fn_args["knowledge"]],
                    )
                    print(f"  [IA gravou novo contexto] {out_l.strip()}")
                except (json.JSONDecodeError, KeyError):
                    pass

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
