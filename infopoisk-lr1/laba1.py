import csv
import gzip
import html
import json
import re
import urllib.parse
import urllib.request
from html.parser import HTMLParser
from pathlib import Path

LENTA_URL = "https://github.com/yutkin/Lenta.Ru-News-Dataset/releases/download/v1.0/lenta-ru-news.csv.gz"
RIA_URL = "https://github.com/RossiyaSegodnya/ria_news_dataset/raw/master/ria.json.gz"
LENTA_ARCHIVE = Path("lenta-ru-news.csv.gz")
RIA_ARCHIVE = Path("ria.json.gz")
OUT = Path("corpus.jsonl")
STATS = Path("corpus_stats.json")
TABLE = Path("documents_table.txt")

LENTA_LIMIT = 30000
RIA_LIMIT = 15000
MIN_TEXT = 200
PREVIEW = 5

# В RIA нет рубрики. Берём по спортивному слову в заголовке.
# Это позволяет набрать ровно 15 000 спортивных статей из датасета ~1M документов.
SPORT_WORDS = (
    "спорт", "футбол", "хоккей", "баскетбол", "теннис", "волейбол",
    "чемпионат", "олимпиад", "зенит", "спартак", "цска", "динамо",
    "биатлон", "шайб", "биатлонист", "фигурист", "лыжник",
    "матч", "лига", "клуб", "игрок", "тренер", "гол", "кубок",
    "чемпион", "медаль", "олимпийск", "сборн", "стадион",
    "футболи", "хоккеи", "вратар", "болельщик", "трансфер", "турнир",
)


class _Text(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.parts = []
        self.skip = 0

    def handle_starttag(self, tag, attrs):
        if tag in ("script", "style"):
            self.skip += 1

    def handle_endtag(self, tag):
        if tag in ("script", "style") and self.skip:
            self.skip -= 1

    def handle_data(self, data):
        if not self.skip and data:
            self.parts.append(data)


def plain(raw):
    """Текст статьи без тегов. В выгрузке RIA абзацы лежат в <p> и <strong>."""
    raw = raw or ""
    if "<" not in raw and "&" not in raw:
        return " ".join(raw.split())
    parser = _Text()
    try:
        parser.feed(raw)
        parser.close()
        text = " ".join(parser.parts)
    except Exception:
        text = html.unescape(re.sub(r"<[^>]+>", " ", raw))
    return " ".join(text.split())


def clip(text, width):
    text = " ".join((text or "").split())
    if len(text) <= width:
        return text
    return text[: width - 1] + "…"


def row(num, source, words, title, url):
    return f"{num:>6} | {clip(source, 12):<12} | {words:>5} | {clip(title, 42):<42} | {clip(url, 42)}"


def download(url, path, label):
    if path.exists():
        print(f"{label}: архив уже есть, {path}")
        return
    print(f"Скачиваю {label}: {url}")
    urllib.request.urlretrieve(url, path)
    print(f"Скачано: {path}, {path.stat().st_size} байт")


def tokens(text):
    return set(re.findall(r"[a-zа-я0-9]+", (text or "").lower().replace("ё", "е")))


def is_sport_title(title):
    toks = tokens(title)
    for word in SPORT_WORDS:
        for tok in toks:
            if tok == word or tok.startswith(word):
                return True
    return False


def write_doc(dst, table, preview, counters, source, url, title, text, topic, tags):
    words = text.split()
    n = counters["n"] + 1
    counters["n"] = n
    counters["text_bytes"] += len(text.encode("utf-8"))
    counters["word_sum"] += len(words)
    counters["by_source"][source] = counters["by_source"].get(source, 0) + 1
    dst.write(json.dumps({
        "id": n,
        "source": source,
        "url": url,
        "title": title,
        "text": text,
        "topic": topic,
        "tags": tags,
        "word_count": len(words),
    }, ensure_ascii=False) + "\n")
    table.write(row(n, source, len(words), title, url) + "\n")
    if counters["by_source"][source] <= PREVIEW:
        preview.append((n, source, len(words), title, url))
    if n % 10000 == 0:
        print(f"сохранено {n}")


def read_lenta(dst, table, preview, counters):
    taken = 0
    with gzip.open(LENTA_ARCHIVE, "rt", encoding="utf-8", newline="") as src:
        for record in csv.DictReader(src):
            if (record.get("topic") or "") != "Спорт":
                continue
            text = plain(record.get("text") or "")
            if len(text) < MIN_TEXT:
                continue
            write_doc(
                dst, table, preview, counters,
                "lenta.ru",
                record.get("url") or "",
                plain(record.get("title") or ""),
                text,
                "Спорт",
                record.get("tags") or "",
            )
            taken += 1
            if taken >= LENTA_LIMIT:
                break
    print(f"lenta.ru: {taken}")
    return taken


def read_ria(dst, table, preview, counters):
    taken = 0
    with gzip.open(RIA_ARCHIVE, "rt", encoding="utf-8") as src:
        for raw in src:
            obj = json.loads(raw)
            title = plain(obj.get("title") or "")
            if not is_sport_title(title):
                continue
            text = plain(obj.get("text") or "")
            if len(text) < MIN_TEXT:
                continue
            # В RIA нет адреса. Собираем поисковую ссылку по заголовку.
            url = "https://ria.ru/search/?query=" + urllib.parse.quote(title[:80])
            write_doc(
                dst, table, preview, counters,
                "ria.ru",
                url,
                title,
                text,
                "Спорт",
                "",
            )
            taken += 1
            if taken >= RIA_LIMIT:
                break
    print(f"ria.ru: {taken}")
    return taken


def main():
    download(LENTA_URL, LENTA_ARCHIVE, "Lenta.ru")
    download(RIA_URL, RIA_ARCHIVE, "RIA.ru")

    counters = {"n": 0, "text_bytes": 0, "word_sum": 0, "by_source": {}}
    preview = []
    header = row("№", "источник", "слов", "заголовок", "url")
    line = "-" * len(header)

    with OUT.open("w", encoding="utf-8") as dst, TABLE.open("w", encoding="utf-8") as table:
        table.write(header + "\n" + line + "\n")
        read_lenta(dst, table, preview, counters)
        read_ria(dst, table, preview, counters)

    n = counters["n"]
    raw = LENTA_ARCHIVE.stat().st_size + RIA_ARCHIVE.stat().st_size
    stats = {
        "sources": [
            {"name": "lenta.ru", "url": LENTA_URL, "documents": counters["by_source"].get("lenta.ru", 0)},
            {"name": "ria.ru", "url": RIA_URL, "documents": counters["by_source"].get("ria.ru", 0)},
        ],
        "topic": "Спорт",
        "raw_bytes": raw,
        "documents": n,
        "extracted_text_bytes": counters["text_bytes"],
        "corpus_file_bytes": OUT.stat().st_size,
        "avg_text_bytes": round(counters["text_bytes"] / n, 1) if n else 0,
        "avg_words": round(counters["word_sum"] / n, 1) if n else 0,
        "lang": "ru",
        "encoding": "utf-8",
    }
    STATS.write_text(json.dumps(stats, ensure_ascii=False, indent=2), encoding="utf-8")

    print()
    print("По источникам:")
    for item in stats["sources"]:
        print(f"  {item['name']}: {item['documents']}")
    print()
    print("Первые документы каждого источника:")
    print(header)
    print(line)
    for item in preview:
        print(row(*item))
    print(line)
    print(f"Полная таблица всех {n} документов: {TABLE}")
    print()
    print(json.dumps(stats, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
