"""Build offline ps5tiengviet 223-game profile & VietHoa database for /data/thuyetminh/viethoa/.

Outputs in release/thuyetminh/viethoa/:
  - catalog_ui.json             : Compact 223-game JSON (with 76 'Việt hóa' badges/sources) for Phone Web UI (:8386/#tm)
  - profiles.tsv                : Pre-built system prompts, TitleIDs, and regions for tm_engine.elf
  - terms.tsv                   : Per-game character/lore glossary terms (3,739 entries) for dynamic AI context
  - common_ui.tsv               : Offline SettingsGlossary + universal game menus/prompts
  - grand-theft-auto-vi.vhbin   : Compact binary script-ordered TranslationMemory (600,000+ GTA VI lines!)
  - grand-theft-auto-vi.tsv     : 6,194 GTA VI menu/phone/mission TSV lines (human-readable fallback)
"""
from __future__ import annotations

import gzip
import json
import re
import shutil
import struct
import unicodedata
from pathlib import Path

import os

HERE = Path(__file__).resolve().parent.parent
DATA_DIR = HERE / "tools" / "data"
SCRATCH = Path(os.environ.get("PSVH_SCRATCH_DIR", str(HERE / "build" / "scratch")))
SCRATCH_CAT = SCRATCH / "game-catalog-v2.json"
SCRATCH_SITE = SCRATCH / "ps5tiengviet_games.json"
SCRATCH_MEMIDX = SCRATCH / "memory_index.json"
REPO_CAT = DATA_DIR / "game-catalog-v2.json"
REPO_SITE = DATA_DIR / "ps5tiengviet_games.json"
REPO_MEMIDX = DATA_DIR / "memory_index.json"
LOCAL_GTA6_JSON = Path.home() / "AppData" / "Local" / "PSTranslate" / "TranslationMemory" / "grand-theft-auto-vi.local.json"
PSVH_ROAMING = Path.home() / "AppData" / "Roaming" / "PSVietHoa Translator"
PSVH_TMP_IDX = Path.home() / "AppData" / "Local" / "Temp" / "PSVietHoa" / "vh-cache" / "index.json"
CT_ROOT = HERE / "console-translator-pc" / "windows" / "PSTranslate"
OUT_DIR = HERE / "release" / "thuyetminh" / "viethoa"

PSVH_NAME_TO_ID: dict[str, str] = {
    "god of war ragnarok": "gow",
    "god of war / ragnarok": "gow",
    "call of duty: modern warfare 4": "cod-mw4",
    "marvel's spider-man remastered": "spider-man-remastered",
    "spider-man: miles morales": "spider-man-miles-morales",
    "marvel's spider-man: miles morales": "spider-man-miles-morales",
    "marvel's wolverine": "marvels-wolverine",
    "marvels wolverine": "marvels-wolverine",
    "dying light: the beast": "dying-light-the-beast",
    "far cry 4": "far-cry-4",
    "far cry 3": "far-cry-3",
    "stellar blade": "stellarblade",
    "split fiction": "split-fiction",
    "onimusha": "onimusha-way-of-the-sword",
    "onimusha: way of the sword": "onimusha-way-of-the-sword",
    "it takes two": "it-takes-two",
    "alan wake remastered": "alan-wake-remastered",
}

TITLE_IDS_MAP: dict[str, list[str]] = {
    "grand-theft-auto-vi": ["PPSA38500", "PPSA01547", "PPSA29660"],
    "gta5": ["PPSA03420", "PPSA03421", "PPSA04264", "CUSA00419", "CUSA00411", "CUSA00880"],
    "wukong": ["PPSA23226", "PPSA23227", "PPSA22059"],
    "rdr2": ["CUSA03041", "CUSA08519", "CUSA08568"],
    "cyberpunk": ["PPSA03974", "PPSA04027", "PPSA04029", "CUSA16596", "CUSA16579", "CUSA18278"],
    "witcher3": ["PPSA10407", "PPSA10408", "PPSA03972", "CUSA05725", "CUSA05574", "CUSA00527"],
    "gow": ["PPSA08329", "PPSA08330", "PPSA08331", "PPSA08332", "CUSA34384", "CUSA34388", "CUSA07408", "CUSA07410"],
    "eldenring": ["PPSA04610", "PPSA04609", "PPSA04608", "CUSA28863", "CUSA28593"],
    "baldursgate": ["PPSA14001", "PPSA14002", "PPSA19290"],
    "lastofus": ["PPSA10662", "PPSA10663", "CUSA07820", "CUSA10249"],
    "the-last-of-us-part-1": ["PPSA03396", "PPSA03397", "PPSA03398", "CUSA00552", "CUSA00557"],
    "the-last-of-us-part-2": ["PPSA10662", "PPSA10663", "CUSA07820", "CUSA10249"],
    "ghost": ["PPSA01497", "PPSA03208", "PPSA03209", "CUSA11456", "CUSA13323"],
    "ghost-of-yotei": ["PPSA26344", "PPSA26345"],
    "horizon": ["PPSA13428", "PPSA13429", "CUSA10237", "CUSA07326", "CUSA01967"],
    "horizon-forbidden-west": ["PPSA04072", "PPSA04073", "PPSA01521", "CUSA28561", "CUSA24705"],
    "resident-evil-4": ["PPSA07411", "PPSA07412", "PPSA09413", "CUSA33387", "CUSA33388"],
    "resident-evil-village": ["PPSA01556", "PPSA01557", "CUSA18017", "CUSA18008"],
    "resident-evil-2": ["PPSA04288", "PPSA04289", "CUSA09193", "CUSA09171"],
    "resident-evil-3": ["PPSA03952", "PPSA03953", "CUSA14168", "CUSA14123"],
    "resident-evil-7": ["PPSA04400", "PPSA04401", "CUSA03962", "CUSA09643"],
    "ff7": ["PPSA08666", "PPSA08667", "PPSA01911", "CUSA07211"],
    "final-fantasy-vii-rebirth": ["PPSA08666", "PPSA08667", "PPSA08668"],
    "final-fantasy-vii-remake": ["PPSA01911", "PPSA01912", "CUSA07211", "CUSA07187"],
    "ff16": ["PPSA10664", "PPSA10665", "PPSA13801"],
    "hogwarts": ["PPSA01593", "PPSA01594", "CUSA12824"],
    "spiderman2": ["PPSA03016", "PPSA03017", "PPSA08338"],
    "spider-man-remastered": ["PPSA01411", "PPSA01412", "CUSA02299", "CUSA11993"],
    "spider-man-miles-morales": ["PPSA01416", "PPSA01417", "CUSA17722", "CUSA17776"],
    "stellarblade": ["PPSA13196", "PPSA13197", "PPSA13198"],
    "uncharted4": ["PPSA05389", "PPSA05684", "CUSA00341", "CUSA00917"],
    "uncharted-the-lost-legacy": ["PPSA05389", "CUSA07737", "CUSA07875"],
    "uncharted-nathan-drake-collection": ["CUSA02320", "CUSA02826"],
    "alanwake2": ["PPSA02571", "PPSA02572"],
    "silenthill2": ["PPSA08710", "PPSA08711", "PPSA21160"],
    "kcd2": ["PPSA21704", "PPSA21705"],
    "kingdom-come-deliverance": ["CUSA07238", "CUSA15610"],
    "persona5": ["PPSA05109", "PPSA05110", "CUSA17416", "CUSA17419"],
    "persona-3-reload": ["PPSA10872", "PPSA10873", "CUSA37521"],
    "persona-4-golden": ["CUSA33873", "CUSA33874"],
    "metaphor-refantazio": ["PPSA15209", "PPSA15210", "CUSA44482"],
    "lies-of-p": ["PPSA10261", "PPSA10262", "CUSA36897"],
    "sekiro": ["CUSA12047", "CUSA13801", "CUSA13910"],
    "bloodborne": ["CUSA00900", "CUSA00207", "CUSA03173", "CUSA01363"],
    "demons-souls-ps5": ["PPSA01342", "PPSA01341"],
    "dark-souls-3": ["CUSA03388", "CUSA03434", "CUSA08692"],
    "detroit": ["CUSA08344", "CUSA08308", "CUSA09417"],
    "heavy-rain": ["CUSA02533", "CUSA02356", "CUSA03220"],
    "beyond-two-souls": ["CUSA00513", "CUSA00512"],
    "until-dawn": ["PPSA15416", "PPSA15417", "CUSA00359", "CUSA00194"],
    "ratchet-clank-rift-apart": ["PPSA01473", "PPSA01474"],
    "sackboy": ["PPSA01289", "PPSA01290", "CUSA06313", "CUSA13556"],
    "returnal": ["PPSA01284", "PPSA01285"],
    "deathstranding": ["PPSA01950", "PPSA01951", "CUSA11260", "CUSA12605"],
    "death-stranding2": ["PPSA02015", "PPSA02016"],
    "days-gone": ["PPSA28181", "CUSA08966", "CUSA09175"],
    "jedi-survivor": ["PPSA07783", "PPSA07784"],
    "jedi-fallen-order": ["PPSA02198", "PPSA02199", "CUSA12539"],
    "dying-light2": ["PPSA02261", "PPSA04111", "CUSA12584"],
    "dying-light-the-beast": ["PPSA24190", "PPSA24191"],
    "marvels-wolverine": ["PPSA03671", "PPSA03672"],
    "far-cry-4": ["CUSA00496", "CUSA00462"],
    "far-cry-3": ["CUSA10357", "CUSA10326"],
    "alan-wake-remastered": ["PPSA01924", "PPSA01925", "CUSA26513", "CUSA26514"],
    "monster-hunter-wilds": ["PPSA07862", "PPSA07863"],
    "monster-hunter-world": ["CUSA07713", "CUSA07708", "CUSA09554"],
    "it-takes-two": ["PPSA02342", "PPSA02343", "CUSA16746"],
    "split-fiction": ["PPSA25352", "PPSA25353"],
    "a-way-out": ["CUSA07995", "CUSA08004"],
    "clair-obscur-expedition-33": ["PPSA17599", "PPSA17600"],
    "ac-shadows": ["PPSA20396", "PPSA20397"],
    "assassins-creed-valhalla": ["PPSA01491", "PPSA01490", "CUSA18522"],
    "assassins-creed-mirage": ["PPSA07230", "PPSA07231", "CUSA33151"],
    "assassins-creed-origins": ["CUSA05855", "CUSA05625"],
    "assassins-creed-odyssey": ["CUSA09311", "CUSA09303"],
    "assassins-creed-iv-black-flag": ["CUSA00010", "CUSA00009"],
    "assassins-creed-unity": ["CUSA00663", "CUSA00605"],
    "assassins-creed-syndicate": ["CUSA02389", "CUSA02376"],
    "control": ["PPSA01949", "PPSA01952", "CUSA11461"],
    "dead-space-2023": ["PPSA03845", "PPSA03846"],
    "dragons-dogma-2": ["PPSA09663", "PPSA09664"],
    "diablo-iv": ["PPSA02442", "PPSA02443", "CUSA25236"],
    "devil-may-cry-5": ["PPSA01442", "PPSA01443", "CUSA08216"],
    "like-a-dragon-infinite-wealth": ["PPSA10654", "PPSA10655", "CUSA35611"],
    "yakuza-0": ["CUSA05133", "CUSA05070"],
    "yakuza-kiwami": ["CUSA06997", "CUSA07615"],
    "judgment": ["PPSA02759", "CUSA13197"],
    "lost-judgment": ["PPSA03786", "CUSA28183"],
    "batman-arkham-knight": ["CUSA00133", "CUSA00135", "CUSA01764"],
    "rise-of-the-ronin": ["PPSA04539", "PPSA04540"],
    "wo-long-fallen-dynasty": ["PPSA08774", "PPSA08775", "CUSA34857"],
    "nioh-2": ["PPSA01997", "CUSA15532"],
    "nioh": ["PPSA01996", "CUSA07113"],
    "sifu": ["PPSA05756", "PPSA05757", "CUSA25761"],
    "armored-core-6": ["PPSA06774", "PPSA06775", "CUSA32200"],
    "space-marine-2": ["PPSA04452", "PPSA04453"],
    "the-first-berserker-khazan": ["PPSA20653", "PPSA20654"],
    "nier-automata": ["CUSA04551", "CUSA04480"],
    "nier-replicant": ["CUSA18774", "CUSA18742"],
    "final-fantasy-xv": ["CUSA01633", "CUSA01615"],
    "final-fantasy-xii": ["CUSA05532", "CUSA05531"],
    "tales-of-arise": ["PPSA02794", "PPSA02795", "CUSA16787"],
    "skyrim": ["PPSA03746", "PPSA03747", "CUSA05333"],
    "fallout-4": ["PPSA09016", "PPSA09017", "CUSA02962", "CUSA03448"],
    "hades": ["PPSA03355", "CUSA27690"],
    "hades-2": ["PPSA25010"],
    "far-cry-6": ["PPSA01491", "PPSA01876", "CUSA15778"],
    "far-cry-5": ["CUSA05904", "CUSA05847"],
    "ghostwire-tokyo": ["PPSA03422", "PPSA03423"],
    "plague-tale-innocence": ["PPSA02388", "CUSA11032"],
    "plague-tale-requiem": ["PPSA05366", "PPSA05367"],
    "infamous-second-son": ["CUSA00223", "CUSA00004"],
    "shadow-of-the-colossus": ["CUSA08034", "CUSA08809"],
    "the-last-guardian": ["CUSA03627", "CUSA03745"],
    "sleeping-dogs": ["CUSA01111", "CUSA01004"],
    "subnautica": ["PPSA02454", "CUSA13529"],
    "subnautica-below-zero": ["PPSA02456", "CUSA18059"],
}

STYLE_NOTES: dict[str, str] = {
    "military": "Giọng nền: lính và chỉ huy, câu ngắn, mệnh lệnh dứt khoát, đối thoại đời thường thì tự nhiên.",
    "myth": "Giọng nền: thần thoại, trang trọng vừa phải, thần linh xưng ta, không dùng tiếng lóng hiện đại.",
    "japan": "Giọng nền: bối cảnh Nhật, lễ độ, trọng vai vế; không giữ hậu tố -san/-sama, chuyển thành cách gọi tiếng Việt.",
    "modern": "Giọng nền: đời thường hiện đại, tự nhiên như phim lồng tiếng, không văn vở.",
    "street": "Giọng nền: đường phố, bỗ bã, tiếng lóng có kiểm soát, chửi thề đúng độ nặng của câu gốc.",
    "wuxia": "Giọng nền: cổ phong, kiếm hiệp, dùng từ Hán Việt vừa phải, dễ hiểu.",
    "western": "Giọng nền: miền Tây hoang dã, mộc, bụi bặm, câu ngắn.",
    "scifi": "Giọng nền: khoa học viễn tưởng, thuật ngữ nhất quán, câu gọn.",
    "horror": "Giọng nền: kinh dị, căng, ngập ngừng; giữ khoảng lặng của câu gốc.",
}

UNIVERSAL_GAME_UI: list[tuple[str, str]] = [
    ("New Game", "Trò chơi mới"), ("New Story", "Cốt truyện mới"), ("Continue", "Tiếp tục"),
    ("Resume", "Tiếp tục chơi"), ("Resume Game", "Tiếp tục game"), ("Load Game", "Tải game"),
    ("Load", "Tải lưu"), ("Save Game", "Lưu game"), ("Save", "Lưu"), ("Autosave", "Lưu tự động"),
    ("Saving...", "Đang lưu..."), ("Loading...", "Đang tải..."), ("Chapters", "Chọn chương"),
    ("Chapter", "Chương"), ("Options", "Tùy chọn"), ("Extras", "Phần thêm"), ("Bonus", "Nội dung thêm"),
    ("Credits", "Đội ngũ sản xuất"), ("Quit", "Thoát"), ("Quit Game", "Thoát game"),
    ("Quit to Main Menu", "Về menu chính"), ("Main Menu", "Menu chính"),
    ("Return to Title Screen", "Về màn hình chính"), ("Title Screen", "Màn hình chính"),
    ("Retry", "Thử lại"), ("Restart", "Chơi lại"), ("Restart Checkpoint", "Chơi lại từ điểm lưu"),
    ("Checkpoint Reached", "Đã qua điểm lưu"), ("Mission Complete", "Hoàn thành nhiệm vụ"),
    ("Mission Completed", "Hoàn thành nhiệm vụ"), ("Mission Passed", "Hoàn thành nhiệm vụ"),
    ("Mission Failed", "Nhiệm vụ thất bại"), ("Quest Completed", "Hoàn thành nhiệm vụ"),
    ("New Objective", "Mục tiêu mới"), ("Objective Updated", "Cập nhật mục tiêu"),
    ("Objective Complete", "Hoàn thành mục tiêu"), ("Objectives", "Mục tiêu"), ("Quests", "Nhiệm vụ"),
    ("Main Quest", "Nhiệm vụ chính"), ("Side Quest", "Nhiệm vụ phụ"), ("Inventory", "Túi đồ"),
    ("Items", "Vật phẩm"), ("Equipment", "Trang bị"), ("Weapons", "Vũ khí"), ("Armor", "Giáp"),
    ("Skills", "Kỹ năng"), ("Skill Tree", "Cây kỹ năng"), ("Abilities", "Năng lực"),
    ("Upgrades", "Nâng cấp"), ("Upgrade", "Nâng cấp"), ("Crafting", "Chế tạo"), ("Craft", "Chế tạo"),
    ("Journal", "Nhật ký"), ("Codex", "Từ điển"), ("Tutorials", "Hướng dẫn"), ("Tutorial", "Hướng dẫn"),
    ("Fast Travel", "Dịch chuyển nhanh"), ("Photo Mode", "Chế độ chụp ảnh"),
    ("Performance Mode", "Chế độ hiệu năng"), ("Fidelity Mode", "Chế độ chất lượng hình"),
    ("Quality Mode", "Chế độ chất lượng"), ("Balanced Mode", "Chế độ cân bằng"),
    ("Ray Tracing", "Dò tia (Ray Tracing)"), ("HDR", "HDR"), ("Yes", "Có"), ("No", "Không"),
    ("OK", "OK"), ("Close", "Đóng"), ("Next", "Tiếp"), ("Previous", "Trước"), ("Skip", "Bỏ qua"),
    ("Skip Cutscene", "Bỏ qua đoạn phim"), ("Hold to Skip", "Giữ để bỏ qua"),
    ("Press Any Button", "Nhấn phím bất kỳ"), ("Press X to Continue", "Nhấn X để tiếp tục"),
    ("Press X to Start", "Nhấn X để bắt đầu"), ("Press Options", "Nhấn nút Options"),
    ("Are you sure?", "Bạn có chắc không?"),
    ("Unsaved progress will be lost.", "Tiến trình chưa lưu sẽ bị mất."),
    ("Do not turn off your console.", "Không tắt máy khi đang lưu dữ liệu."),
    ("Easy", "Dễ"), ("Normal", "Thường"), ("Hard", "Khó"), ("Very Hard", "Rất khó"),
    ("Story Mode", "Chế độ cốt truyện"), ("New Game+", "Chơi mới+ (New Game+)"),
    ("New Game Plus", "Chơi mới+ (New Game+)"), ("You Died", "Bạn đã tử trận"),
    ("Game Over", "Kết thúc"), ("Wasted", "Bị hạ gục"), ("Busted", "Bị bắt"),
    ("Level Up", "Lên cấp"), ("Locked", "Đã khóa"), ("Unlocked", "Đã mở khóa"),
    ("Equip", "Trang bị"), ("Unequip", "Tháo trang bị"), ("Use", "Sử dụng"), ("Drop", "Vứt bỏ"),
    ("Buy", "Mua"), ("Sell", "Bán"), ("Talk", "Nói chuyện"), ("Examine", "Xem xét"),
    ("Inspect", "Kiểm tra"), ("Open", "Mở"), ("Take", "Lấy"), ("Pick Up", "Nhặt"),
    ("Search", "Tìm kiếm"), ("Heal", "Hồi máu"), ("Stealth", "Lén lút"),
]


def esc(s: str) -> str:
    return (s or "").replace("\\", "\\\\").replace("\t", " ").replace("\r", "").replace("\n", "\\n").strip()


def plain_name(s: str) -> str:
    s = unicodedata.normalize("NFKD", (s or "").lower()).replace("đ", "d")
    s = "".join(c for c in s if not unicodedata.combining(c))
    return " ".join(re.findall(r"[a-z0-9]+", s))


def tm_mem_key_py(text: str, keep_label: bool = False) -> str:
    """Exact 1:1 port of C# TranslationMemory.Key & C++ tm_mem_key."""
    s = text.lower()
    s = (
        unicodedata.normalize("NFKD", s)
        .replace("đ", "d")
        .replace("ð", "d")
        .replace("þ", "p")
        .replace("ø", "o")
        .replace("æ", "ae")
        .replace("ß", "ss")
    )
    s = "".join(c for c in s if not unicodedata.combining(c))
    if not keep_label:
        colon = s.find(":")
        if 0 <= colon <= 40:
            head = s[:colon]
            if not any(p in head for p in (".", "!", "?")):
                w = [x for x in head.split() if x]
                if 1 <= len(w) <= 3:
                    s = s[colon + 1 :]
    trans = str.maketrans({"1": "l", "|": "l", "!": "l", "0": "o", "5": "s"})
    s = s.translate(trans).replace("rn", "m")
    out = []
    sp = True
    for ch in s:
        if "a" <= ch <= "z":
            out.append(ch)
            sp = False
        elif not sp:
            out.append(" ")
            sp = True
    if out and out[-1] == " ":
        out.pop()
    return "".join(out)


def write_vhbin(out_path: Path, pairs: list[tuple[str, str]]) -> int:
    """Write PSVHBIN1 flat arena file:
       Header (16 bytes): b'PSVHBIN1' + uint32 count + uint32 reserved(0)
       Offsets ((count + 1) * 8 bytes): [uint32 key_off, uint32 vi_off] * (count + 1)
       key_arena (bytes): concatenated ASCII keys
       vi_arena  (bytes): concatenated UTF-8 Vietnamese translations
    """
    key_chunks: list[bytes] = []
    vi_chunks: list[bytes] = []
    offs = bytearray()
    k_off = 0
    v_off = 0
    kept = 0
    for k, vi in pairs:
        if not k or not vi:
            continue
        kb = k.encode("ascii", errors="ignore")
        vb = vi.encode("utf-8")
        if not kb or not vb:
            continue
        offs += struct.pack("<II", k_off, v_off)
        key_chunks.append(kb)
        vi_chunks.append(vb)
        k_off += len(kb)
        v_off += len(vb)
        kept += 1
    offs += struct.pack("<II", k_off, v_off)
    with out_path.open("wb") as f:
        f.write(b"PSVHBIN1")
        f.write(struct.pack("<II", kept, 0))
        f.write(offs)
        for kb in key_chunks:
            f.write(kb)
        for vb in vi_chunks:
            f.write(vb)
    return kept


def parse_settings_glossary() -> list[tuple[str, str]]:
    cs = (CT_ROOT / "Core" / "Translation" / "SettingsGlossary.cs").read_text(encoding="utf-8")
    m = re.search(r'Build\("""(.*?)"""\)', cs, re.S)
    out: list[tuple[str, str]] = []
    if not m:
        return out
    for raw in m.group(1).splitlines():
        if "=" not in raw:
            continue
        k, v = raw.split("=", 1)
        k, v = k.strip(), v.strip()
        if k and v:
            out.append((k, v))
    return out


def build_prompt(g: dict) -> str:
    name = g["name"]
    genre = g["genre"]
    guidance = (g.get("guidance") or "").strip()
    spk = (g.get("speakerGuidance") or "Giữ giọng lời gốc, không bịa vai vế.").strip()
    facts = (g.get("characterFacts") or "Nhân vật ngoài dữ liệu: chưa rõ giới/quan hệ, không đoán theo tên.").strip()
    style_note = STYLE_NOTES.get(g.get("style") or "", "")
    parts = [
        f"Dịch OCR tiếng Anh của game {name} ({genre}) sang tiếng Việt.",
        "Giữ nghĩa, cảm xúc, mức chửi thề; không thêm tình tiết, giải câu đố hay đoán phần mất chữ. Chỉ sửa OCR chắc chắn. Giữ tên riêng chưa rõ, số, phím, biến {name}/%s và thứ tự dòng.",
        "Hội thoại tự nhiên như phim/game Việt hóa bản quyền; menu/vật phẩm ngắn gọn; nhiệm vụ rõ mục tiêu; lựa chọn hội thoại giữ điểm nhìn.",
        f"Chỉ nhận người nói khi có nhãn Tên: thoại hoặc [Tên]. Khi nhãn xác nhận: {spk}",
        f"XƯNG HÔ: {facts}",
    ]
    if style_note:
        parts.append(style_note)
    if guidance:
        parts.append("VĂN PHONG VÀ THUẬT NGỮ:\n" + guidance)
    parts.append("ĐẦU RA BẮT BUỘC: Chỉ xuất duy nhất bản dịch tiếng Việt của câu hiện tại, không kèm nhãn giải thích hay Markdown.")
    return "\n".join(parts)


def convert_regions(pc_regions: list | None) -> list[dict]:
    if not pc_regions:
        return []
    res = []
    for i, r in enumerate(pc_regions[:6]):
        rect = r.get("rect")
        if isinstance(rect, list) and len(rect) == 2 and len(rect[0]) == 2 and len(rect[1]) == 2:
            x, y = float(rect[0][0]), float(rect[0][1])
            w, h = float(rect[1][0]), float(rect[1][1])
        elif isinstance(rect, dict):
            x = float(rect.get("x", 0.14))
            y = float(rect.get("y", 0.78))
            w = float(rect.get("width", 0.72))
            h = float(rect.get("height", 0.17))
        else:
            continue
        if w <= 0.01 or h <= 0.01:
            continue
        res.append({
            "name": (r.get("name") or f"Vùng {i+1}")[:40],
            "x": round(max(0.0, min(0.98, x)), 4),
            "y": round(max(0.0, min(0.98, y)), 4),
            "w": round(max(0.02, min(1.0 - max(0.0, x), w)), 4),
            "h": round(max(0.02, min(1.0 - max(0.0, y), h)), 4),
        })
    return res


def main():
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    for s, d in ((SCRATCH_CAT, REPO_CAT), (SCRATCH_SITE, REPO_SITE), (SCRATCH_MEMIDX, REPO_MEMIDX)):
        if s.exists() and not d.exists():
            shutil.copy2(s, d)

    catalog = json.loads((REPO_CAT if REPO_CAT.exists() else SCRATCH_CAT).read_text(encoding="utf-8"))
    games = list(catalog["games"])
    if not any(g.get("id") == "alan-wake-remastered" for g in games):
        games.append({
            "id": "alan-wake-remastered",
            "name": "Alan Wake Remastered",
            "genre": "Kinh dị tâm lý",
            "style": "horror",
            "summary": "Có bộ câu Việt hóa sẵn để đối chiếu khi dịch.",
            "terms": [],
        })

    site_by_name: dict[str, dict] = {}
    if REPO_SITE.exists():
        sd = json.loads(REPO_SITE.read_text(encoding="utf-8"))
        for c in sd.get("all", []):
            site_by_name[plain_name(c["name"])] = c

    server_vh_ids: set[str] = set()
    if REPO_MEMIDX.exists():
        md = json.loads(REPO_MEMIDX.read_text(encoding="utf-8"))
        for k in ("games", "free", "disk", "unlabeled"):
            for gid in md.get(k) or []:
                server_vh_ids.add(gid)

    # 1. Extract GTA VI TSV + Full 670k-line VHBIN if local.json is present
    gta6_gz = CT_ROOT / "Resources" / "VietHoa" / "grand-theft-auto-vi.tsv.gz"
    gta6_tsv_out = OUT_DIR / "grand-theft-auto-vi.tsv"
    gta6_vhbin_out = OUT_DIR / "grand-theft-auto-vi.vhbin"
    tsv_pairs: list[tuple[str, str]] = []
    if gta6_gz.exists():
        with gzip.open(gta6_gz, "rt", encoding="utf-8") as fin:
            raw_lines = [ln.rstrip("\r\n") for ln in fin if "\t" in ln]
        gta6_tsv_out.write_text("\n".join(raw_lines) + "\n", encoding="utf-8")
        for ln in raw_lines:
            en, vi = ln.split("\t", 1)
            tsv_pairs.append((tm_mem_key_py(en), vi.strip()))

    gta6_total_lines = len(tsv_pairs)
    if LOCAL_GTA6_JSON.exists():
        print(f"Packing full GTA VI local.json ({LOCAL_GTA6_JSON.stat().st_size:,} bytes)...")
        jd = json.loads(LOCAL_GTA6_JSON.read_text(encoding="utf-8"))
        entries = jd.get("entries", []) if isinstance(jd, dict) else jd
        bin_pairs: list[tuple[str, str]] = []
        for item in entries:
            if not isinstance(item, list) or len(item) < 2:
                continue
            en, vi = (item[0] or "").strip(), (item[1] or "").strip()
            if not en or not vi or en.startswith("qqspk "):
                continue
            k = tm_mem_key_py(en)
            if k:
                bin_pairs.append((k, vi))
        # Append menu/phone/job lines from TSV pack at the end
        bin_pairs.extend(tsv_pairs)
        gta6_total_lines = write_vhbin(gta6_vhbin_out, bin_pairs)
        print(f"  -> Wrote {gta6_total_lines:,} lines to {gta6_vhbin_out.name} ({gta6_vhbin_out.stat().st_size:,} bytes)")

    vh_lines_by_id: dict[str, int] = {"grand-theft-auto-vi": gta6_total_lines}

    # 1b. Pack all local PSVietHoa Translator plain-JSON dialogue packs (God of War Ragnarok, Spider-Man, Wolverine, etc.)
    raw_packs_by_id: dict[str, list[tuple[str, str]]] = {}
    file_to_gid: dict[str, str] = {}
    for src_json in (PSVH_ROAMING / "vh" / "sources.json", PSVH_ROAMING / "vh-client" / "sources.json"):
        if src_json.exists():
            sd = json.loads(src_json.read_text(encoding="utf-8"))
            for item in sd.get("sources") or []:
                gname = (item.get("game") or "").strip().lower()
                gid = PSVH_NAME_TO_ID.get(gname)
                fpath = (item.get("path") or "").strip()
                if gid and fpath:
                    file_to_gid[Path(fpath).name.lower()] = gid
    if PSVH_TMP_IDX.exists():
        td = json.loads(PSVH_TMP_IDX.read_text(encoding="utf-8"))
        for gname, meta in td.items():
            gid = PSVH_NAME_TO_ID.get(gname.strip().lower())
            fn = (meta.get("file") or "").strip().lower()
            if gid and fn:
                file_to_gid[fn] = gid

    # Prefer vh/cache (full xlsx pairs), then fill remaining games from vh-client/cache
    for cache_sub in ("vh/cache", "vh-client/cache"):
        cdir = PSVH_ROAMING / cache_sub
        if not cdir.exists():
            continue
        for jp in sorted(cdir.glob("*.json")):
            jd = json.loads(jp.read_text(encoding="utf-8"))
            src_fn = Path(jd.get("file") or "").name.lower()
            gid = file_to_gid.get(src_fn)
            if not gid or gid in raw_packs_by_id:
                continue
            pairs_raw = jd.get("pairs") or []
            conv: list[tuple[str, str]] = []
            for row in pairs_raw:
                if not isinstance(row, list) or len(row) < 2:
                    continue
                en, vi = (row[0] or "").strip(), (row[1] or "").strip()
                if not en or not vi:
                    continue
                k = tm_mem_key_py(en)
                if k:
                    conv.append((k, vi))
            if conv:
                raw_packs_by_id[gid] = conv

    for gid, conv in sorted(raw_packs_by_id.items()):
        out_bin = OUT_DIR / f"{gid}.vhbin"
        cnt = write_vhbin(out_bin, conv)
        vh_lines_by_id[gid] = cnt
        server_vh_ids.add(gid)
        print(f"  -> Packed {gid}.vhbin: {cnt:,} lines ({out_bin.stat().st_size:,} bytes)")

    # 2. Build common_ui.tsv
    ui_map: dict[str, str] = {}
    for k, v in UNIVERSAL_GAME_UI:
        ui_map[k] = v
    for k, v in parse_settings_glossary():
        ui_map[k] = v
    common_lines = [f"{k}\t{v}" for k, v in ui_map.items()]
    (OUT_DIR / "common_ui.tsv").write_text("\n".join(common_lines) + "\n", encoding="utf-8")

    # 3. Build profiles.tsv, terms.tsv, and catalog_ui.json
    profiles_tsv: list[str] = []
    terms_tsv: list[str] = []
    ui_games: list[dict] = []
    vh_badge_count = 0

    for g in games:
        gid = g["id"].strip()
        tids = list(dict.fromkeys([*(g.get("titleIDs") or []), *TITLE_IDS_MAP.get(gid, [])]))
        regions = convert_regions(g.get("pcRegions"))
        if not regions:
            regions = [{"name": "Phụ đề chính", "x": 0.14, "y": 0.77, "w": 0.72, "h": 0.18}]

        reg_spec = ";".join(f"{r['name'].replace(';',' ').replace(',',' ')},{r['x']},{r['y']},{r['w']},{r['h']}" for r in regions)
        tids_csv = ",".join(tids)
        prompt = build_prompt(g)

        sc = site_by_name.get(plain_name(g["name"])) or {}
        has_vh_badge = bool(sc.get("vh")) or (gid in server_vh_ids)
        if has_vh_badge:
            vh_badge_count += 1
        viethoa_lines = vh_lines_by_id.get(gid, 0)

        terms = g.get("terms") or []
        for t in terms:
            term_name = (t.get("term") or "").strip()
            note = (t.get("note") or "").strip()
            if not term_name or not note:
                continue
            kind = (t.get("kind") or "term").strip()
            gender = (t.get("gender") or "").strip()
            aliases = [term_name] + [a.strip() for a in (t.get("aliases") or []) if a and a.strip()]
            names_pipe = "|".join(dict.fromkeys(aliases))
            terms_tsv.append(f"{gid}\t{esc(kind)}\t{esc(gender)}\t{esc(names_pipe)}\t{esc(note)}")

        profiles_tsv.append("\t".join([
            esc(gid),
            esc(g["name"]),
            esc(g["genre"]),
            esc(g.get("style") or ""),
            esc(tids_csv),
            esc(reg_spec),
            esc(prompt),
        ]))

        ui_games.append({
            "id": gid,
            "name": g["name"],
            "genre": g["genre"],
            "summary": g.get("summary") or "",
            "style": g.get("style") or "",
            "terms": len(terms),
            "viethoa": viethoa_lines,
            "vh_badge": has_vh_badge,
            "vh_scope": sc.get("scope") or "",
            "vh_source": sc.get("source") or "",
            "title_ids": tids,
            "regions": regions,
        })

    (OUT_DIR / "profiles.tsv").write_text("\n".join(profiles_tsv) + "\n", encoding="utf-8")
    (OUT_DIR / "terms.tsv").write_text("\n".join(terms_tsv) + "\n", encoding="utf-8")
    (OUT_DIR / "catalog_ui.json").write_text(
        json.dumps({
            "revision": catalog.get("revision", 99),
            "count": len(ui_games),
            "vh_badge_count": vh_badge_count,
            "common_ui_lines": len(common_lines),
            "games": ui_games,
        }, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )

    print(f"Built VietHoa DB in {OUT_DIR}:")
    print(f"  - Profiles       : {len(profiles_tsv)} games ({vh_badge_count} with ps5tiengviet 'Việt hóa' badge)")
    print(f"  - Glossary terms : {len(terms_tsv)} character/lore entries")
    print(f"  - Common UI TSV  : {len(common_lines)} instant offline UI/settings lines")
    print(f"  - GTA VI Offline : {gta6_total_lines:,} full script-ordered lines")
    for fn in sorted(OUT_DIR.iterdir()):
        print(f"  - {fn.name:30s}: {fn.stat().st_size:,} bytes")


if __name__ == "__main__":
    main()
