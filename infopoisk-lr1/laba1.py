import csv
import gzip
import json
import urllib.request
from pathlib import Path

URL = "https://github.com/yutkin/Lenta.Ru-News-Dataset/releases/download/v1.0/lenta-ru-news.csv.gz"
ARCHIVE = Path("lenta-ru-news.csv.gz")
OUT = Path("corpus.jsonl")
STATS = Path("corpus_stats.json")
TABLE = Path("documents_table.txt")
TARGET = 50000
PREVIEW = 30


def clip(text, width):
    text = " ".join((text or "").split())
    if len(text) <= width:
        return text
    return text[: width - 1] + "…"


def row(num, words, title, url):
    return f"{num:>6} | {words:>5} | {clip(title, 52):<52} | {clip(url, 48)}"


if not ARCHIVE.exists():
    print("Скачиваю архив Lenta.ru (~340 МБ)...")
    urllib.request.urlretrieve(URL, ARCHIVE)
    print("Скачано.")

n = 0
text_bytes = 0
word_sum = 0
preview = []

header = row("№", "слов", "заголовок", "url")
line = "-" * len(header)

with gzip.open(ARCHIVE, "rt", encoding="utf-8", newline="") as src, \
        OUT.open("w", encoding="utf-8") as dst, \
        TABLE.open("w", encoding="utf-8") as table:
    table.write(header + "\n" + line + "\n")
    for record in csv.DictReader(src):
        if (record.get("topic") or "") != "Спорт":
            continue
        text = (record.get("text") or "").strip()
        if len(text) < 200:
            continue
        words = text.split()
        n += 1
        text_bytes += len(text.encode("utf-8"))
        word_sum += len(words)
        title = record.get("title") or ""
        url = record.get("url") or ""
        dst.write(json.dumps({
            "id": n,
            "url": url,
            "title": title,
            "text": text,
            "topic": "Спорт",
            "tags": record.get("tags") or "",
            "word_count": len(words),
        }, ensure_ascii=False) + "\n")
        table.write(row(n, len(words), title, url) + "\n")
        if n <= PREVIEW:
            preview.append((n, len(words), title, url))
        if n % 10000 == 0:
            print(f"сохранено {n}")
        if n >= TARGET:
            break

raw = ARCHIVE.stat().st_size
extracted = OUT.stat().st_size
stats = {
    "source": URL,
    "topic": "Спорт",
    "raw_bytes": raw,
    "documents": n,
    "extracted_text_bytes": text_bytes,
    "corpus_file_bytes": extracted,
    "avg_text_bytes": round(text_bytes / n, 1) if n else 0,
    "avg_words": round(word_sum / n, 1) if n else 0,
    "lang": "ru",
    "encoding": "utf-8",
}
STATS.write_text(json.dumps(stats, ensure_ascii=False, indent=2), encoding="utf-8")

print()
print("Загруженные документы (первые", len(preview), "из", n, "):")
print(header)
print(line)
for item in preview:
    print(row(*item))
print(line)
print(f"Полная таблица всех {n} документов: {TABLE}")
print()
print(json.dumps(stats, ensure_ascii=False, indent=2))
