#!/usr/bin/env python3
"""从 ECDICT (MIT, github.com/skywind3000/ECDICT) 生成板子上用的离线英汉词典.

输出到 OUT_DIR (TF 卡上的 spell/dict/):
  dict.dat  每行一条: word \t ipa \t zh \t def_en   (或 form \t =lemma, 表示屈折形式指向原形)
  dict.idx  按 word 排序的定长记录 32 字节: word (26 字节, 0 结尾, 小写) + uint16 LE 常用度 (越小越常用, 变形为 65535)
            + uint32 LE 偏移 (dict.dat 内)
  zh.dat    中文反查: 每行 "中文\t英文1\t英文2..." (最多 5 个, 常用的、第一个意思就是它的排前面)
  zh.idx    按中文 (UTF-8 字节序) 排序的定长记录 32 字节: 中文 (28 字节, 0 结尾, 最多 8 个汉字) + uint32 LE 偏移 (zh.dat 内)
  dict.txt  说明与来源
只收: 有中文释义, 且带考试标签 (中考/高考/四六级/考研/托福/雅思/GRE) 或常用 (BNC/COCA 词频前 30000) 的词.
屏幕字库只有 GB2312 汉字与部分音标, 不支持的字符替换或删去.
用法: build_dict.py ecdict.csv OUT_DIR [examples.tsv]
例句来自 tools/build_examples.py (Tatoeba, CC-BY 2.0 FR), 每行多两列: 英文例句 \t 中文翻译
"""
import csv, struct, sys, os, re

src, out = sys.argv[1], sys.argv[2]
examples = {}
if len(sys.argv) > 3:
    with open(sys.argv[3], encoding="utf-8") as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if len(p) >= 3: examples[p[0]] = (p[1].replace("\t", " "), p[2].replace("\t", " "))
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

POS_RE = re.compile(r"^(vi|vt|v|n|a|adj|adv|ad|prep|conj|pron|int|interj|num|art|aux|abbr)\.\s*")
WN_POS = {"v": "v", "vi": "v", "vt": "v", "aux": "v", "n": "n", "a": "as", "adj": "as", "adv": "r", "ad": "r"}
PER_POS = 3  # 每个词性最多留几个意思: ECDICT 原文常有十几个, 小屏上太乱

def zh_lines(t):
    """返回 [(词性, '去, 走, 达到')]; 去掉 [医] [计] [网络] 等专业/网络释义"""
    out = []
    for l in t.replace("\\n", "\n").split("\n"):
        l = l.strip()
        if not l or l.startswith("[") or l.startswith("("): continue
        m = POS_RE.match(l)
        pos = m.group(1) if m else ""
        body = l[m.end():] if m else l
        parts = [x.strip() for x in re.split(r"[,，;；]", body) if x.strip()]
        out.append((pos, ", ".join(parts[:PER_POS])))
    return out

def zh(t):
    lines = zh_lines(t)[:3]
    return cut(gb("；".join((p + ". " if p else "") + b for p, b in lines)), ZH_MAX)

try:  # WordNet 有义项使用频率 (SemCor 统计), 用它选最常用的英文释义
    from nltk.corpus import wordnet as _wn
    _wn.synsets("go")
except Exception:
    _wn = None
    print("提示: 没装 nltk/wordnet, 英文释义退回 ECDICT 原顺序")

def wn_best(w):
    if _wn is None: return ""
    best = None
    for syn in _wn.synsets(w.replace(" ", "_")):
        for lem in syn.lemmas():
            if lem.name().lower().replace("_", " ") == w:
                c = lem.count()
                if best is None or c > best[0]: best = (c, syn.definition())
    return best[1] if best and best[0] > 0 else ""

def den(d, t, w=""):
    b = wn_best(w)
    if b: return cut(gb(b), DEF_MAX)
    """英文释义: 取和中文第一个词性一致的那条 (ECDICT 的英文来自 WordNet, 名词总排在前面, 直接取第一条常常是冷门义)"""
    defs = [l.strip() for l in d.replace("\\n", "\n").split("\n") if l.strip()]
    if not defs: return ""
    want = ""
    zl = zh_lines(t)
    if zl: want = WN_POS.get(zl[0][0], "")
    pick = defs[0]
    if want:
        for l in defs:
            m = re.match(r"^([a-z])\.?\s", l)
            if m and m.group(1) in want: pick = l; break
    pick = re.sub(r"^[a-z]\.?\s+", "", pick)
    return cut(gb(pick), DEF_MAX)

entries = {}
forms = {}
rank_of = {}
zh_terms = {}  # 中文 -> {英文词: 分数}, 分数越小越靠前

ZH_TERM_RE = re.compile(r"^[\u4e00-\u9fff]{1,8}$")
ZH_MAX_WORDS = 5

def gb_ok(s):
    try:
        s.encode("gb2312"); return True
    except UnicodeEncodeError:
        return False

def add_zh_terms(lw, translation, tags, rank):
    """把一个英文词的中文释义拆成一个个中文词, 记进反查表"""
    r = rank
    if "zk" in tags or "gk" in tags: r *= 0.5   # 中考/高考词优先
    if " " in lw: r = r * 1.5 + 3000            # 词组靠后
    li = 0
    for l in translation.replace("\\n", "\n").split("\n"):
        l = l.strip()
        if not l or l.startswith("[") or l.startswith("("): continue
        m = POS_RE.match(l)
        body = l[m.end():] if m else l
        body = re.sub(r"[（(\[【〈<].*?[）)\]】〉>]", "", body)
        parts = [x.strip() for x in re.split(r"[,，;；、/]", body) if x.strip()]
        for pi, t in enumerate(parts):
            t = t.replace("…", "").replace("...", "").strip()
            cands = [(t, 1.0)]
            if len(t) > 2 and t[-1] in "的地": cands.append((t[:-1], 1.3))  # 美丽的 -> 也能用 美丽 查到
            for tt, mul in cands:
                if not ZH_TERM_RE.match(tt) or not gb_ok(tt): continue
                score = (r + 300) * (1 + 1.0 * li + 0.5 * pi) * mul
                d = zh_terms.setdefault(tt, {})
                if lw not in d or d[lw] > score: d[lw] = score
        li += 1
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
        ex = examples.get(lw, ("", ""))
        entries[lw] = (ipa(row["phonetic"]), zh(row["translation"]), den(row["definition"], row["translation"], lw), cut(gb(ex[0]), 150), cut(gb(ex[1]), 90))
        rank_of[lw] = rank
        add_zh_terms(lw, row["translation"], tags, rank)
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
# 中文反查: 只留词典里的原形词 (变形词如 computers 不要)
zh_rows = []
for term, d in zh_terms.items():
    ws = [w for w, _ in sorted(d.items(), key=lambda x: x[1]) if w in entries and len(entries[w]) > 1 and w not in forms]
    if ws: zh_rows.append((term.encode("utf-8"), ws[:ZH_MAX_WORDS]))
zh_rows.sort(key=lambda x: x[0])
with open(os.path.join(out, "zh.dat"), "wb") as dat, open(os.path.join(out, "zh.idx"), "wb") as idx:
    for tb, ws in zh_rows:
        off = dat.tell()
        dat.write(tb + b"\t" + "\t".join(ws).encode("ascii") + b"\n")
        idx.write(tb + b"\0" * (28 - len(tb)) + struct.pack("<I", off))
with open(os.path.join(out, "dict.txt"), "w", encoding="utf-8") as t:
    t.write("离线英汉词典, 数据来自 ECDICT (MIT License, Copyright (c) Linwei), https://github.com/skywind3000/ECDICT\n")
    t.write("例句来自 Tatoeba (tatoeba.org), CC-BY 2.0 FR\n")
    t.write(f"有例句的词 {sum(1 for e in entries.values() if len(e)>1 and e[3])}\n")
    t.write(f"词条 {sum(1 for e in entries.values() if len(e)>1)}, 变形 {sum(1 for e in entries.values() if len(e)==1)}\n")
    t.write(f"中文反查 {len(zh_rows)} 个中文词\n")
print(open(os.path.join(out, "dict.txt"), encoding="utf-8").read())
