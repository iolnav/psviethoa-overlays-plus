"""Generate compact runtime assets for VieNeu-TTS v3 Nano on PS5:
  1. voices_v3_nano.bin : null_spk, null_style, and all 11 preset voices (float32)
  2. vi_g2p.tsv         : Vietnamese syllable + common English word -> IPA lexicon
                          generated from sea_g2p (exact match with PC VieNeu).
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

import numpy as np

sys.stdout.reconfigure(encoding="utf-8")

HERE = Path(__file__).resolve().parent.parent
NANO_DIR = HERE / "models" / "tts" / "vieneu_nano"
VIENEU_LIB = Path.home() / "AppData" / "Local" / "PCNET Dich Game" / "goi-giong" / "thu-vien"
VOICES_JSON = VIENEU_LIB / "vieneu" / "assets" / "voices_v3_nano.json"


def build_voices_bin() -> None:
    c = np.load(NANO_DIR / "constants.npz")
    null_spk = c["null_spk"].astype("<f4").reshape(192)
    null_style = c["null_style"].astype("<f4").reshape(50 * 256)

    data = json.loads(VOICES_JSON.read_text(encoding="utf-8"))
    presets = data["presets"]
    default_voice = data.get("default_voice", "Trúc Ly")
    names = list(presets.keys())
    def_idx = names.index(default_voice) if default_voice in names else 0

    def pad_str(s: str, n: int) -> bytes:
        b = s.encode("utf-8")[: n - 1]
        return b + b"\x00" * (n - len(b))

    out = bytearray()
    out += struct.pack("<4sIII", b"VNVO", 1, len(names), def_idx)
    out += null_spk.tobytes()
    out += null_style.tobytes()
    for name in names:
        v = presets[name]
        desc = v.get("description", "")
        gender = v.get("gender", "")
        disp = f"{name} — {desc}" if desc else name
        spk = np.asarray(v["speaker_emb"], dtype="<f4").reshape(192)
        style = np.asarray(v["style"], dtype="<f4").reshape(50 * 256)
        out += pad_str(name, 64)
        out += pad_str(disp, 128)
        out += pad_str(gender, 16)
        out += pad_str(desc, 128)
        out += spk.tobytes()
        out += style.tobytes()

    dst = NANO_DIR / "voices_v3_nano.bin"
    dst.write_bytes(out)
    print(f"OK {dst} ({len(out)} bytes, {len(names)} voices, default={names[def_idx]})")


# Tone tables for Vietnamese vowels: [ngang, huyền, hỏi, ngã, sắc, nặng]
TONE_VOWELS = {
    "a": "aàảãáạ",
    "ă": "ăằẳẵắặ",
    "â": "âầẩẫấậ",
    "e": "eèẻẽéẹ",
    "ê": "êềểễếệ",
    "i": "iìỉĩíị",
    "o": "oòỏõóọ",
    "ô": "ôồổỗốộ",
    "ơ": "ơờởỡớợ",
    "u": "uùủũúụ",
    "ư": "ưừửữứự",
    "y": "yỳỷỹýỵ",
}


def apply_tone(rhyme: str, tone: int) -> list[str]:
    """Generate tone-marked forms (both old & new orthography where applicable)."""
    if tone == 0:
        return [rhyme]
    vpos = [i for i, ch in enumerate(rhyme) if ch in TONE_VOWELS]
    if not vpos:
        return []
    # Main vowel priority: ê, ơ, ô, â, ă first
    special = [i for i in vpos if rhyme[i] in "êơôâă"]
    targets = []
    if special:
        targets.append(special[0])
    elif len(vpos) == 1:
        targets.append(vpos[0])
    elif len(vpos) == 2:
        # Both old (hoa->hòa) and new (hoa->hoà) orthography
        has_coda = vpos[-1] < len(rhyme) - 1
        if has_coda:
            targets.append(vpos[1])
        else:
            targets.append(vpos[0])
            targets.append(vpos[1])
    else:
        targets.append(vpos[1])

    out = []
    for idx in dict.fromkeys(targets):
        ch = rhyme[idx]
        s = rhyme[:idx] + TONE_VOWELS[ch][tone] + rhyme[idx + 1 :]
        out.append(s)
    return out


def build_vi_g2p() -> None:
    sys.path.insert(0, str(VIENEU_LIB))
    from sea_g2p import G2P

    g2p = G2P(lang="vi")

    onsets = [
        "", "b", "c", "ch", "d", "đ", "g", "gh", "gi", "h", "k", "kh",
        "l", "m", "n", "ng", "ngh", "nh", "p", "ph", "qu", "r", "s",
        "t", "th", "tr", "v", "x",
    ]
    # Open + closed rhymes (stop-coda rhymes only take sắc/nặng, tones 4 & 5)
    open_rhymes = [
        "a", "ai", "ao", "au", "ay", "am", "an", "ang", "anh",
        "ăm", "ăn", "ăng",
        "âu", "ây", "âm", "ân", "âng",
        "e", "eo", "em", "en", "eng",
        "ê", "êu", "êm", "ên", "ênh",
        "i", "ia", "iu", "im", "in", "inh", "iêu", "iêm", "iên", "iêng",
        "o", "oi", "om", "on", "ong", "oong",
        "oa", "oai", "oao", "oay", "oam", "oan", "oang", "oanh",
        "oă", "oăm", "oăn", "oăng",
        "oe", "oeo", "oen",
        "ô", "ôi", "ôm", "ôn", "ông",
        "ơ", "ơi", "ơm", "ơn",
        "u", "ua", "ui", "um", "un", "ung",
        "uâ", "uây", "uân", "uâng",
        "uê", "uên", "uênh",
        "uô", "uôi", "uôm", "uôn", "uông",
        "uơ",
        "uy", "uya", "uyu", "uyn", "uynh", "uyên",
        "ư", "ưa", "ưi", "ưu", "ưm", "ưn", "ưng",
        "ươ", "ươi", "ươu", "ươm", "ươn", "ương",
        "y", "ya", "yêu", "yêm", "yên",
    ]
    stop_rhymes = [
        "ac", "ach", "ap", "at",
        "ăc", "ăp", "ăt",
        "âc", "âp", "ât",
        "ec", "ep", "et",
        "êch", "êp", "êt",
        "ic", "ich", "ip", "it", "iêc", "iêp", "iêt",
        "oc", "op", "ot", "ooc",
        "oac", "oach", "oap", "oat", "oăc", "oăt", "oet",
        "ôc", "ôp", "ôt",
        "ơp", "ơt",
        "uc", "up", "ut", "uât", "uêt", "uôc", "uôt", "uyt", "uych", "uyêt",
        "ưc", "ưt", "ươc", "ươp", "ươt",
        "yêt",
    ]

    words: set[str] = set()
    for o in onsets:
        for r in open_rhymes:
            # Spelling constraints (c/k, g/gh, ng/ngh)
            first_v = r[0]
            front = first_v in "eêiy"
            if o in ("k", "gh", "ngh") and not front:
                continue
            if o in ("c", "g", "ng") and front:
                continue
            if o == "qu" and r[0] == "u":
                continue
            for tone in range(6):
                for tr in apply_tone(r, tone):
                    words.add(o + tr)
        for r in stop_rhymes:
            first_v = r[0]
            front = first_v in "eêiy"
            if o in ("k", "gh", "ngh") and not front:
                continue
            if o in ("c", "g", "ng") and front:
                continue
            if o == "qu" and r[0] == "u":
                continue
            for tone in (4, 5):
                for tr in apply_tone(r, tone):
                    words.add(o + tr)

    # Special valid Vietnamese words (gì, giêng, giết, quốc, quý, ...)
    words.update([
        "gì", "gìn", "giữ", "giữa", "giết", "giêng", "giếng", "giềng",
        "quốc", "quý", "quỳ", "quỷ", "quỹ", "quỵ", "quýt", "quých",
        "kỹ", "kỳ", "kỷ", "ký", "kỵ", "lý", "lỳ", "lỷ", "lỹ", "lỵ",
        "mỹ", "mỳ", "tỷ", "tỵ", "sỹ", "sĩ", "hỷ", "vỹ",
    ])
    # Common gaming / English words (do NOT include Vietnamese vowels a/e/i/o/u/y
    # which sea_g2p would otherwise keep as Vietnamese; only add multi-letter words
    # and consonants that aren't standalone Vietnamese words)
    words.update([
        "game", "play", "start", "stop", "save", "load", "menu", "map",
        "boss", "quest", "level", "item", "items", "skill", "skills",
        "hp", "mp", "xp", "exp", "npc", "fps", "ps5", "ps4", "hdr", "tv",
        "ok", "yes", "no", "on", "off", "auto", "new", "continue", "exit",
        "settings", "options", "audio", "video", "control", "controls",
        "attack", "defense", "magic", "weapon", "armor", "shield", "sword",
        "gun", "ammo", "health", "stamina", "mana", "gold", "money", "shop",
        "store", "inventory", "mission", "chapter", "story", "mode", "hard",
        "normal", "easy", "pro", "online", "offline", "server", "player",
        "team", "win", "lose", "victory", "defeat", "dead", "kill", "hit",
        "combo", "critical", "damage", "heal", "buff", "debuff", "poison",
        "fire", "ice", "water", "wind", "earth", "light", "dark", "shadow",
        "king", "queen", "knight", "dragon", "hero", "hotel", "city", "street",
        "police", "car", "bike", "phone", "call", "message", "mail", "email",
        "password", "login", "account", "profile", "studio", "photo",
    ])

    word_list = sorted(words)
    print(f"Phonemizing {len(word_list)} words with sea_g2p...")
    # Batch phonemize without punc_norm so no trailing '.' is added
    BATCH = 1000
    pairs: list[tuple[str, str]] = []
    for i in range(0, len(word_list), BATCH):
        chunk = word_list[i : i + BATCH]
        phs = g2p.phonemize_batch(chunk, punc_norm=False)
        for w, ph in zip(chunk, phs):
            ph = ph.strip()
            if ph:
                pairs.append((w, ph))
    # Force pure Vietnamese vowel pronunciations for single-letter Vietnamese words
    vi_overrides = {"e": "ˈɛ", "a": "ˈaː", "o": "ˈɔ", "i": "ˈi", "u": "ˈu", "y": "ˈi"}
    pair_map = dict(pairs)
    pair_map.update(vi_overrides)
    pairs = sorted(pair_map.items())

    dst = NANO_DIR / "vi_g2p.tsv"
    with dst.open("w", encoding="utf-8", newline="\n") as f:
        for w, ph in pairs:
            f.write(f"{w}\t{ph}\n")
    print(f"OK {dst} ({dst.stat().st_size} bytes, {len(pairs)} entries)")


if __name__ == "__main__":
    build_voices_bin()
    build_vi_g2p()
