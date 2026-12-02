#!/usr/bin/env python3
"""Synthesises one WAV per line of a narration script with Piper TTS.

    tts_lines.py lines.txt out_dir model.onnx [length_scale]

Writes out_dir/000.wav, 001.wav, ... (mono, the voice's native rate). Lines that are
empty produce no file. Requires `pip install piper-tts` and a voice model
(e.g. `python -m piper.download_voices en_US-lessac-high`).
"""
import sys
import wave
from pathlib import Path

from piper import PiperVoice, SynthesisConfig


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    lines = Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    voice = PiperVoice.load(sys.argv[3])
    config = SynthesisConfig(length_scale=float(sys.argv[4]) if len(sys.argv) > 4 else 1.1,
                             noise_scale=0.6, noise_w_scale=0.7)
    for i, text in enumerate(lines):
        text = text.strip()
        if not text:
            continue
        with wave.open(str(out / f"{i:03d}.wav"), "wb") as w:
            voice.synthesize_wav(text, w, syn_config=config)
        print(f"{i:03d}  {text}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
