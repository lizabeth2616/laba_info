import csv
import gzip
import json
import re
import tarfile
import urllib.request
from pathlib import Path

LENTA_URL = "https://github.com/yutkin/Lenta.Ru-News-Dataset/releases/download/v1.0/lenta-ru-news.csv.gz"
GAZETA_URL = "https://github.com/IlyaGusev/gazeta/releases/download/2.0/gazeta_jsonl_v2.tar.gz"
LENTA_ARCHIVE = Path("lenta-ru-news.csv.gz")
GAZETA_ARCHIVE = Path("gazeta_jsonl_v2.tar.gz")
OUT = Path("corpus.jsonl")
STATS = Path("corpus_stats.json")
TABLE = Path("documents_table.txt")

LENTA_LIMIT = 30000
GAZETA_LIMIT = 15000
MIN_TEXT = 200
PREVIEW = 5

# В Gazeta нет рубрики. Чистый признак спорта — /sport/ в адресе.
# Таких статей в выгрузке около 12 800. Добор по заголовку — только если
# адрес не из культуры, политики или бизнеса.
SPORT_WORDS = (
    "спорт", "футбол", "хоккей", "баскетбол", "теннис", "волейбол",
    "чемпионат", "олимпиад", "зенит", "спартак", "цска", "динамо",
    "биатлон", "шайб", "биатлонист", "фигурист", "лыжник",
    "матч", "лига", "клуб", "игрок", "тренер", "гол", "кубок",
    "чемпион", "медаль", "олимпийск", "сборн", "стадион",
    "футболи", "хоккеи", "вратар", "болельщик", "трансфер", "турнир",
)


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


def sport_hits(toks):
    n = 0
    for word in SPORT_WORDS:
        for tok in toks:
            if tok == word or tok.startswith(word):
                n += 1
                break
    return n


def is_sport(title, text, url):
    # В Gazeta нет рубрики. Чистый признак спорта — /sport/ в адресе.
    if "/sport/" in (url or "").lower():
        return True
    # Добираем по заголовку, но не из культуры, политики и бизнеса.
    bad = ("/culture/", "/politics/", "/business/", "/social/", "/science/", "/tech/")
    low = (url or "").lower()
    if any(part in low for part in bad):
        return False
    return sport_hits(tokens(title)) >= 1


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
            text = (record.get("text") or "").strip()
            if len(text) < MIN_TEXT:
                continue
            write_doc(
                dst, table, preview, counters,
                "lenta.ru",
                record.get("url") or "",
                record.get("title") or "",
                text,
                "Спорт",
                record.get("tags") or "",
            )
            taken += 1
            if taken >= LENTA_LIMIT:
                break
    print(f"lenta.ru: {taken}")
    return taken


def read_gazeta(dst, table, preview, counters):
    # Сначала все с /sport/ в адресе, потом добор по заголовку.
    # Так первые документы Gazeta — спортивные, а не культура.
    first = []
    extra = []
    with tarfile.open(GAZETA_ARCHIVE, "r:gz") as tar:
        members = [m for m in tar if m.name.endswith(".jsonl")]
        for member in members:
            handle = tar.extractfile(member)
            if handle is None:
                continue
            for raw in handle:
                obj = json.loads(raw)
                title = obj.get("title") or ""
                text = (obj.get("text") or "").strip()
                url = obj.get("url") or ""
                if len(text) < MIN_TEXT:
                    continue
                if not is_sport(title, text, url):
                    continue
                item = (url, title, text)
                if "/sport/" in url.lower():
                    first.append(item)
                else:
                    extra.append(item)
    taken = 0
    for url, title, text in first + extra:
        if taken >= GAZETA_LIMIT:
            break
        write_doc(
            dst, table, preview, counters,
            "gazeta.ru", url, title, text, "Спорт", "",
        )
        taken += 1
    print(f"gazeta.ru: {taken} (из них с /sport/ в адресе: {len(first)})")
    return taken


def main():
    download(LENTA_URL, LENTA_ARCHIVE, "Lenta.ru")
    download(GAZETA_URL, GAZETA_ARCHIVE, "Gazeta.ru")

    counters = {"n": 0, "text_bytes": 0, "word_sum": 0, "by_source": {}}
    preview = []
    header = row("№", "источник", "слов", "заголовок", "url")
    line = "-" * len(header)

    with OUT.open("w", encoding="utf-8") as dst, TABLE.open("w", encoding="utf-8") as table:
        table.write(header + "\n" + line + "\n")
        read_lenta(dst, table, preview, counters)
        read_gazeta(dst, table, preview, counters)

    n = counters["n"]
    raw = LENTA_ARCHIVE.stat().st_size + GAZETA_ARCHIVE.stat().st_size
    stats = {
        "sources": [
            {"name": "lenta.ru", "url": LENTA_URL, "documents": counters["by_source"].get("lenta.ru", 0)},
            {"name": "gazeta.ru", "url": GAZETA_URL, "documents": counters["by_source"].get("gazeta.ru", 0)},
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
