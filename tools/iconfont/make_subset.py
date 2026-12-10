#!/usr/bin/env python3
"""Material Symbols Outlined を必要グリフだけにサブセット化し、
FILL 0 / FILL 1 の静的インスタンスを2本作る（モックと同じ
wght 400 / GRAD 0 / opsz 24）。"""
import io, os, sys
from pathlib import Path
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

# 入力: 可変フォント MaterialSymbolsOutlined.ttf のパス。
# 引数1 または環境変数 MATERIAL_SYMBOLS_TTF で指定する。
# 既定はリポジトリ相対の tools/iconfont/fonts/ 配下
# （upstream から取得してそこへ置く想定。取得元は README.md 参照）。
# 出力先は引数2 または環境変数 ICONFONT_OUT_DIR、既定は
# app/macos/Resources/（同梱フォントの配置先）。
_REPO = Path(__file__).resolve().parents[2]
SRC = (sys.argv[1] if len(sys.argv) > 1
       else os.environ.get("MATERIAL_SYMBOLS_TTF")
       or str(_REPO / "tools/iconfont/fonts/MaterialSymbolsOutlined.ttf"))
OUT_DIR = (sys.argv[2] if len(sys.argv) > 2
           else os.environ.get("ICONFONT_OUT_DIR")
           or str(_REPO / "app/macos/Resources"))

GLYPHS = {
    "add": 0xE145, "arrow_back": 0xE5C4, "arrow_forward": 0xE5C8,
    "auto_awesome": 0xE65F, "auto_fix_high": 0xE663, "bolt": 0xEA0B,
    "cancel": 0xE888,
    "check_circle": 0xF0BE, "chevron_left": 0xE5CB,
    "chevron_right": 0xE5CC, "close": 0xE5CD, "contrast": 0xEB37,
    "dark_mode": 0xE51C, "delete": 0xE92E, "edit": 0xF097,
    "emoji_events": 0xEA23, "error": 0xF8B6, "fast_rewind": 0xE020,
    "folder": 0xE2C7, "folder_open": 0xE2C8, "keyboard": 0xE312,
    "language": 0xEA07,
    "keyboard_arrow_down": 0xE313, "keyboard_arrow_up": 0xE316,
    "library_add": 0xE03C, "library_music": 0xE030,
    "menu_book": 0xEA19,
    "more_horiz": 0xE5D3, "play_arrow": 0xE037,
    "playlist_add": 0xE03B, "queue_music": 0xE03D, "replay": 0xE042,
    "restart_alt": 0xF053, "schedule": 0xEFD6,
    "search": 0xEF7A, "settings": 0xE8B8,
    "smart_display": 0xF06A, "speed": 0xE9E4,
    "sports_esports": 0xEA28, "star": 0xF09A, "stop": 0xE047,
    "storage": 0xE1DB,
    "sync": 0xE627, "visibility": 0xE8F4, "volume_up": 0xE050,
    "warning": 0xF083,
}

unicodes = sorted(GLYPHS.values())
opts = subset.Options()
opts.name_IDs = ["*"]
opts.layout_features = ["*"]
opts.hinting = False
opts.notdef_outline = True
font = subset.load_font(SRC, opts)
ss = subset.Subsetter(opts)
ss.populate(unicodes=unicodes)
ss.subset(font)
buf = io.BytesIO()
font.save(buf)
buf.seek(0)
base = TTFont(buf)
print("subset glyphs:", base["maxp"].numGlyphs)

def make_instance(fill, path, family, psname, fullname, subfamily="Regular"):
    f = TTFont(io.BytesIO(buf.getvalue())) if False else None
    import copy
    f = copy.deepcopy(base)
    instancer.instantiateVariableFont(
        f, {"FILL": fill, "GRAD": 0, "opsz": 24, "wght": 400},
        inplace=True)
    name = f["name"]
    for nid, s in [(1, family), (2, subfamily), (3, psname),
                   (4, fullname), (6, psname), (16, family),
                   (17, subfamily)]:
        name.setName(s, nid, 3, 1, 0x409)
        name.setName(s, nid, 1, 0, 0)
    f.save(path)
    print("wrote", path)

os.makedirs(OUT_DIR, exist_ok=True)
make_instance(0, f"{OUT_DIR}/MaterialSymbolsOutlined.ttf",
              "Material Symbols Outlined", "MaterialSymbolsOutlined",
              "Material Symbols Outlined")
make_instance(1, f"{OUT_DIR}/MaterialSymbolsOutlined-Filled.ttf",
              "Material Symbols Outlined Filled",
              "MaterialSymbolsOutlined-Filled",
              "Material Symbols Outlined Filled")
