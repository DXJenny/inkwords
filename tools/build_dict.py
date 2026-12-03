#!/usr/bin/env python3
"""从 ECDICT (MIT, github.com/skywind3000/ECDICT) 生成板子上用的离线英汉词典.

输出到 OUT_DIR (TF 卡上的 spell/dict/):
  dict.dat  每行一条: word \t ipa \t zh \t def_en   (或 form \t =lemma, 表示屈折形式指向原形)
  dict.idx  按 word 排序的定长记录 32 字节: word (26 字节, 0 结尾, 小写) + uint16 LE 常用度 (越小越常用, 变形为 65535)
            + uint32 LE 偏移 (dict.dat 内)
  dict.txt  说明与来源
只收: 有中文释义, 且带考试标签 (中考/高考/四六级/考研/托福/雅思/GRE) 或常用 (BNC/COCA 词频前 30000) 的词.
屏幕字库只有 GB2312 汉字与部分音标, 不支持的字符替换或删去.
用法: build_dict.py ecdict.csv OUT_DIR
"""
import csv, struct, sys, os, re

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
WORD_MAX = 25
IPA_MAP = {"ә": "ə", "'": "ˈ", ",": "ˌ", "ɚ": "ər", "ɝ": "ɜr", "ʳ": "r", "ˑ": "", "ɫ": "l", "ɒ": "ɒ"}
ZH_MAX = 150   # 字节上限 (UTF-8), 板子上 zh 缓冲 96 字节以上的部分在固件里再截
DEF_MAX = 200

def ok_word(w):
    return 1 <= len(w) <= WORD_MAX and all(c.isascii() and (c.isalpha() or c in " -'.") for c in w)

def gb(s):
    o = []
    for ch in s:
        if ch.isascii():
            o.append(ch); continue
        try:
            ch.encode("gb2312"); o.append(ch)
        except UnicodeEncodeError:
            o.append({"–": "-", "—": "-", "…": "...", "“": '"', "”": '"', "‘": "'", "’": "'", "；": "；"}.get(ch, ""))
    return "".join(o)

def cut(s, n):
    b = s.encode("utf-8")
    if len(b) <= n: return s
    b = b[:n]
    while b:
        try: return b.decode("utf-8").rstrip(" ,;，；") + "…" if False else b.decode("utf-8").rstrip(" ,;，；")
        except UnicodeDecodeError: b = b[:-1]
    return ""

def ipa(p):
    p = p.strip()
    if not p: return ""
    p = "".join(IPA_MAP.get(c, c) for c in p)
    return "/" + p + "/"

def zh(t):
    lines = [l.strip() for l in t.replace("\\n", "\n").split("\n") if l.strip()]
    lines = [l for l in lines if not l.startswith("[网络]")][:3]
    return cut(gb("；".join(lines)), ZH_MAX)

def den(d):
    first = d.replace("\\n", "\n").split("\n")[0].strip()
    first = re.sub(r"^[a-z]\s+", "", first)  # ECDICT 的词性缩写 "s ", "n "
    return cut(gb(first), DEF_MAX)

entries = {}
forms = {}
rank_of = {}
with open(src, encoding="utf-8") as f:
    for row in csv.DictReader(f):
        w = row["word"].strip()
        lw = w.lower()
        if not ok_word(w) or not row["translation"].strip(): continue
        tags = row["tag"].split()
        frq = int(row["frq"] or 0); bnc = int(row["bnc"] or 0)
        if not (tags or 0 < frq <= 30000 or 0 < bnc <= 30000): continue
        if lw in entries and w != lw: continue  # 同一小写形式优先小写原词
        ranks = [r for r in (frq, bnc) if r > 0]
        rank = min(min(ranks) if ranks else 60000, 60000)
        entries[lw] = (ipa(row["phonetic"]), zh(row["translation"]), den(row["definition"]))
        rank_of[lw] = rank
        for part in row["exchange"].split("/"):
            if ":" not in part: continue
            k, v = part.split(":", 1)
            if k in ("p", "d", "i", "3", "s", "r", "t") and ok_word(v):
                forms.setdefault(v.lower(), lw)

for fm, lemma in forms.items():
    if fm not in entries:
        entries[fm] = ("=" + lemma,)

keys = sorted(entries)
with open(os.path.join(out, "dict.dat"), "wb") as dat, open(os.path.join(out, "dict.idx"), "wb") as idx:
    for k in keys:
        off = dat.tell()
        e = entries[k]
        line = k + "\t" + "\t".join(e) + "\n"
        line = line.replace("\r", " ")
        dat.write(line.encode("utf-8"))
        kb = k.encode("ascii")
        idx.write(kb + b"\0" * (26 - len(kb)) + struct.pack("<HI", rank_of.get(k, 65535), off))
with open(os.path.join(out, "dict.txt"), "w", encoding="utf-8") as t:
    t.write("离线英汉词典, 数据来自 ECDICT (MIT License, Copyright (c) Linwei), https://github.com/skywind3000/ECDICT\n")
    t.write(f"词条 {sum(1 for e in entries.values() if len(e)==3)}, 变形 {sum(1 for e in entries.values() if len(e)==1)}\n")
print(open(os.path.join(out, "dict.txt"), encoding="utf-8").read())
