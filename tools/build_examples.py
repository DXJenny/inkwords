#!/usr/bin/env python3
"""从 Tatoeba (CC-BY 2.0 FR, tatoeba.org) 的英中句对里, 给每个词挑一条简单例句.

用法:
  build_examples.py tatoeba OUT.tsv sentences.csv links.csv ecdict.csv
      sentences.csv / links.csv 是 https://downloads.tatoeba.org/exports/ 里 sentences.tar.bz2 / links.tar.bz2 解开的文件
  build_examples.py pairs OUT.tsv pairs.txt ecdict.csv
      pairs.txt: 每行 "英文\t中文\t..." (manythings.org/anki 的格式), 主要用来本地测试
输出 OUT.tsv: 每行 word \t 英文例句 \t 中文翻译 \t tatoeba 英文句子编号
挑选规则 (给初中生看):
  - 中文转成简体, 而且每个字都在 GB2312 里 (板子字库只有 GB2312)
  - 英文 4~12 个词, 中文不超过 28 个字
  - 句子里其他词尽量常用 (按 ECDICT 的词频), 越短越简单越好
  - 去掉涉及暴力、色情、毒品、自杀等内容的句子
"""
import csv, re, sys, opencc

BAD = set("""
kill killed kills killing killer murder murdered murderer suicide die died dies dying dead death corpse
blood bloody gun guns shoot shot shooting rifle bomb bombs bullet knife stab stabbed weapon weapons war
sex sexy sexual naked nude rape raped kiss kissed kissing kisses breast breasts porn prostitute pregnant
drug drugs cocaine heroin marijuana weed drunk beer wine vodka whisky whiskey alcohol cigarette cigarettes smoke smoking
hell damn shit fuck fucking bitch bastard ass stupid idiot hate hated hates ugly fat
prison jail arrested police steal stole stolen thief rob robbed hang hanged gay lesbian divorce divorced
hitler nazi god jesus church religion
""".split())
WORD_RE = re.compile(r"[a-z]+(?:'[a-z]+)?")
cc = opencc.OpenCC("t2s")


def gb_ok(s):
    try:
        s.encode("gb2312")
        return True
    except UnicodeEncodeError:
        return False


def load_ecdict(path):
    rank, lemma_of = {}, {}
    with open(path, encoding="utf-8") as f:
        for row in csv.DictReader(f):
            w = row["word"].strip().lower()
            if not w.isalpha():
                continue
            ranks = [int(x) for x in (row["frq"] or 0, row["bnc"] or 0) if int(x) > 0]
            if ranks and (w not in rank or min(ranks) < rank[w]):
                rank[w] = min(ranks)
            for part in row["exchange"].split("/"):
                if ":" in part:
                    k, v = part.split(":", 1)
                    if k in ("p", "d", "i", "3", "s", "r", "t") and v.isalpha():
                        lemma_of.setdefault(v.lower(), w)
    return rank, lemma_of


def clean_zh(z):
    z = cc.convert(z.strip())
    z = z.replace(",", "，").replace("?", "？").replace("!", "！")
    return z


def pairs_from_txt(path):
    with open(path, encoding="utf-8") as f:
        for i, line in enumerate(f):
            p = line.rstrip("\n").split("\t")
            if len(p) >= 2:
                m = re.search(r"#(\d+)", p[2]) if len(p) > 2 else None
                yield p[0], p[1], m.group(1) if m else str(i)


def pairs_from_tatoeba(sent_path, link_path):
    eng, cmn = {}, {}
    with open(sent_path, encoding="utf-8") as f:
        for line in f:
            p = line.rstrip("\n").split("\t")
            if len(p) < 3:
                continue
            if p[1] == "eng":
                eng[p[0]] = p[2]
            elif p[1] == "cmn":
                cmn[p[0]] = p[2]
    print(f"英文句子 {len(eng)}, 中文句子 {len(cmn)}", file=sys.stderr)
    with open(link_path, encoding="utf-8") as f:
        for line in f:
            a, _, b = line.rstrip("\n").partition("\t")
            if a in eng and b in cmn:
                yield eng[a], cmn[b], a


def main():
    mode, out = sys.argv[1], sys.argv[2]
    if mode == "tatoeba":
        src = pairs_from_tatoeba(sys.argv[3], sys.argv[4])
        rank, lemma_of = load_ecdict(sys.argv[5])
    else:
        src = pairs_from_txt(sys.argv[3])
        rank, lemma_of = load_ecdict(sys.argv[4])

    best = {}  # lemma -> (score, en, zh, id)
    seen = set()
    n_pairs = 0
    for en, zh, sid in src:
        n_pairs += 1
        en = en.strip()
        if (en, sid) in seen:
            continue
        seen.add((en, sid))
        toks = WORD_RE.findall(en.lower())
        if not (4 <= len(toks) <= 12) or any(t in BAD for t in toks):
            continue
        if not en[:1].isupper() or en[-1] not in ".?!":
            continue
        zh = clean_zh(zh)
        if not zh or len(zh) > 28 or not gb_ok(zh) or re.search(r"[A-Za-z]{3,}", zh):
            continue
        # 句子难度: 其他词里不常用的越多越难
        def r(t):
            return rank.get(lemma_of.get(t, t), rank.get(t, 60000))
        base = abs(len(toks) - 7) * 3
        lemmas = {}
        for t in toks:
            lemmas.setdefault(lemma_of.get(t, t), t)
            if "'" in t:
                lemmas.setdefault(t.split("'")[0], t)
        for lem in lemmas:
            hard = sum(1 for t in toks if lemma_of.get(t, t) != lem and r(t) > 3000)
            score = base + hard * 10 + (2 if "Tom" in en else 0) + (0 if zh.endswith(("。", "？", "！")) else 4)
            cur = best.get(lem)
            if cur is None or score < cur[0]:
                best[lem] = (score, en, zh, sid)
    with open(out, "w", encoding="utf-8") as f:
        for lem in sorted(best):
            s, en, zh, sid = best[lem]
            f.write(f"{lem}\t{en}\t{zh}\t{sid}\n")
    print(f"句对 {n_pairs}, 有例句的词 {len(best)}", file=sys.stderr)


if __name__ == "__main__":
    main()
