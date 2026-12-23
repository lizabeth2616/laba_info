#!/usr/bin/env python3
"""Поисковый робот. Единственный аргумент — путь к YAML-конфигу.

Документы и очередь лежат в MongoDB.
"""

import hashlib
import json
import signal
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urldefrag, urljoin, urlparse

import requests
import yaml
from bs4 import BeautifulSoup
from pymongo import MongoClient

SKIP_EXT = (
    ".jpg", ".jpeg", ".png", ".gif", ".webp", ".svg", ".ico",
    ".pdf", ".zip", ".mp4", ".css", ".js", ".woff", ".woff2",
)

STOP = threading.Event()
LOCK = threading.Lock()
STATE = {}


def die(msg):
    print(msg, file=sys.stderr)
    sys.exit(2)


def normalize(url, domain):
    if not url:
        return None
    url, _ = urldefrag(url.strip())
    parsed = urlparse(url)
    if parsed.scheme not in ("http", "https"):
        return None
    host = parsed.netloc.lower()
    if host != domain:
        return None
    path = parsed.path or "/"
    if path != "/" and path.endswith("/"):
        path = path[:-1]
    low = path.lower()
    if low.endswith(SKIP_EXT):
        return None
    return f"{parsed.scheme}://{host}{path}"


class Store:
    """Документы и очередь в MongoDB. url — ключ документа."""

    def __init__(self, client, db_name):
        self.db = client[db_name]
        self.docs = self.db["documents"]
        self.queue = self.db["queue"]
        self.docs.create_index("source")
        self.queue.create_index([("robot", 1), ("status", 1)])
        # Прерванная страница снова становится следующей.
        self.queue.update_many({"status": "inflight"}, {"$set": {"status": "pending"}})

    def seed(self, robot):
        url = normalize(robot["start_url"], robot["domain"])
        if not url:
            return
        self.queue.update_one(
            {"_id": url},
            {"$setOnInsert": {
                "robot": robot["name"],
                "depth": 0,
                "status": "pending",
                "recrawl": 0,
            }},
            upsert=True,
        )

    def claim(self, robot_name, only_recrawl=False):
        query = {"robot": robot_name, "status": "pending"}
        if only_recrawl:
            query["recrawl"] = 1
        doc = self.queue.find_one(query, sort=[("_id", 1)])
        if not doc:
            return None
        updated = self.queue.update_one(
            {"_id": doc["_id"], "status": "pending"},
            {"$set": {"status": "inflight"}},
        )
        if updated.modified_count != 1:
            return None
        return {
            "id": doc["_id"],
            "url": doc["_id"],
            "depth": doc["depth"],
            "recrawl": doc.get("recrawl", 0),
        }

    def finish(self, job_id, status):
        self.queue.update_one({"_id": job_id}, {"$set": {"status": status}})

    def enqueue(self, robot_name, urls, depth):
        for url in urls:
            self.queue.update_one(
                {"_id": url},
                {"$setOnInsert": {
                    "robot": robot_name,
                    "depth": depth,
                    "status": "pending",
                    "recrawl": 0,
                }},
                upsert=True,
            )

    def schedule_recrawl(self, robot_name, older_than):
        rows = self.docs.find(
            {"source": robot_name, "last_checked_at": {"$lt": older_than}}
        ).sort("last_checked_at", 1).limit(1)
        for row in rows:
            url = row["_id"]
            active = self.queue.find_one(
                {"_id": url, "status": {"$in": ["pending", "inflight"]}}
            )
            if active:
                continue
            self.queue.update_one(
                {"_id": url},
                {"$set": {
                    "robot": robot_name,
                    "depth": 0,
                    "status": "pending",
                    "recrawl": 1,
                }},
                upsert=True,
            )

    def save_document(self, url, html, source, title):
        digest = hashlib.sha256(html.encode("utf-8", "replace")).hexdigest()
        now = int(time.time())
        row = self.docs.find_one({"_id": url})
        if row is None:
            self.docs.insert_one({
                "_id": url,
                "url": url,
                "html": html,
                "source": source,
                "crawled_at": now,
                "content_hash": digest,
                "last_checked_at": now,
                "title": title,
            })
            return "new"
        if row["content_hash"] == digest:
            self.docs.update_one({"_id": url}, {"$set": {"last_checked_at": now}})
            return "same"
        self.docs.update_one(
            {"_id": url},
            {"$set": {
                "html": html,
                "crawled_at": now,
                "content_hash": digest,
                "last_checked_at": now,
                "title": title,
            }},
        )
        return "changed"

    def counts(self, robot_name):
        docs = self.docs.count_documents({"source": robot_name})
        pending = self.queue.count_documents({"robot": robot_name, "status": "pending"})
        return docs, pending

    def recent(self, limit=12):
        return list(self.docs.find().sort("crawled_at", -1).limit(limit))

    def total(self):
        return self.docs.count_documents({})


def connect(uri, db_name):
    client = MongoClient(uri, serverSelectionTimeoutMS=3000)
    try:
        client.admin.command("ping")
    except Exception as exc:
        die(
            "MongoDB не отвечает по адресу "
            + uri
            + ". Запусти сервер: brew services start mongodb-community\n"
            + str(exc)
        )
    return Store(client, db_name)


def fetch(session, url, timeout):
    last = "ошибка"
    for attempt in range(1, 4):
        if STOP.is_set():
            return None, "стоп"
        try:
            response = session.get(url, timeout=timeout, allow_redirects=True)
            if response.status_code in (429, 500, 502, 503, 504):
                last = f"HTTP {response.status_code}"
                time.sleep(0.4 * attempt)
                continue
            if response.status_code != 200:
                return None, f"HTTP {response.status_code}"
            ctype = response.headers.get("Content-Type", "")
            if "html" not in ctype and "text/" not in ctype and ctype:
                return None, "не html"
            if "charset=" not in ctype.lower():
                response.encoding = "utf-8"
            return response.text, None
        except requests.RequestException as exc:
            last = str(exc)
            time.sleep(0.4 * attempt)
    return None, last


def links_from(html, page_url, domain, depth, max_depth):
    if depth >= max_depth:
        return []
    soup = BeautifulSoup(html, "html.parser")
    found = []
    for tag in soup.select("a[href]"):
        nxt = normalize(urljoin(page_url, tag.get("href") or ""), domain)
        if nxt:
            found.append(nxt)
    return found


def title_of(html):
    soup = BeautifulSoup(html, "html.parser")
    if soup.title and soup.title.string:
        return " ".join(soup.title.string.split())[:180]
    return ""


def set_state(name, **kwargs):
    with LOCK:
        STATE.setdefault(name, {})
        STATE[name].update(kwargs)


def robot_loop(store, robot, logic):
    name = robot["name"]
    domain = robot["domain"]
    delay = float(logic.get("delay", 1))
    max_pages = int(logic.get("max_pages", 50000))
    max_depth = int(logic.get("max_depth", 2))
    recrawl_every = int(logic.get("recrawl_every_sec", 3600))
    session = requests.Session()
    session.headers["User-Agent"] = logic.get("user_agent", "MaiIrCrawler/1.0")
    set_state(name, status="старт", current_url="", saved=0, updated=0, unchanged=0, errors=0, queue=0)
    while not STOP.is_set():
        docs, pending = store.counts(name)
        set_state(name, saved=docs, queue=pending)
        store.schedule_recrawl(name, int(time.time()) - recrawl_every)
        only_recrawl = docs >= max_pages
        if only_recrawl:
            set_state(name, status="лимит, только переобход")
        job = store.claim(name, only_recrawl=only_recrawl)
        if not job:
            set_state(name, status="ждёт очередь" if not only_recrawl else "лимит документов", current_url="")
            if STOP.wait(delay):
                break
            continue
        set_state(name, status="переобход" if job["recrawl"] else "качает", current_url=job["url"])
        html, err = fetch(session, job["url"], timeout=15)
        if STOP.is_set() and html is None:
            store.finish(job["id"], "pending")
            break
        if err:
            store.finish(job["id"], "pending" if not err.startswith("HTTP") else "done")
            with LOCK:
                STATE[name]["errors"] = STATE[name].get("errors", 0) + 1
            set_state(name, status=f"повтор: {err}", current_url=job["url"])
            if STOP.wait(delay):
                break
            continue
        kind = store.save_document(job["url"], html, name, title_of(html))
        store.finish(job["id"], "done")
        if not job["recrawl"]:
            store.enqueue(name, links_from(html, job["url"], domain, job["depth"], max_depth), job["depth"] + 1)
        with LOCK:
            if kind == "changed":
                STATE[name]["updated"] = STATE[name].get("updated", 0) + 1
            elif kind == "same":
                STATE[name]["unchanged"] = STATE[name].get("unchanged", 0) + 1
        set_state(name, status="пауза", current_url=job["url"])
        if STOP.wait(delay):
            break
    set_state(name, status="остановлен", current_url="")


PAGE = """<!DOCTYPE html>
<html lang="ru">
<head>
<meta charset="utf-8">
<title>Поисковые роботы</title>
<style>
  body { margin: 0; font-family: Georgia, serif; background: #10140f; color: #efe7d2; }
  header { padding: 28px 36px 8px; }
  h1 { font-weight: normal; font-size: 34px; margin: 0; }
  p.note { color: #b7ad96; margin-top: 8px; }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(320px, 1fr)); gap: 16px; padding: 20px 36px; }
  .card { background: #1c2418; border: 1px solid #3d4a34; padding: 18px 20px; min-height: 180px; }
  .name { font-size: 22px; }
  .status { color: #d7e37a; margin: 8px 0; }
  .url { color: #c8bfa8; word-break: break-all; min-height: 44px; }
  .nums { display: flex; gap: 18px; margin-top: 14px; color: #efe7d2; }
  table { width: calc(100% - 72px); margin: 0 36px 40px; border-collapse: collapse; }
  th, td { text-align: left; padding: 8px 10px; border-bottom: 1px solid #343c2e; font-family: ui-monospace, monospace; font-size: 13px; }
  th { color: #b7ad96; font-weight: normal; }
</style>
</head>
<body>
<header>
  <h1>Поисковые роботы</h1>
  <p class="note">Каждый робот берёт свой следующий URL из MongoDB. Остановка не стирает очередь: следующий запуск продолжает с той же страницы. Уже сохранённая страница перезаписывается только если изменился HTML.</p>
</header>
<section class="grid" id="cards"></section>
<table>
  <thead><tr><th>источник</th><th>когда</th><th>заголовок</th><th>url</th></tr></thead>
  <tbody id="rows"></tbody>
</table>
<script>
function esc(s){
  return (s||'').replace(/[&<>]/g, function(c){
    if(c==='&') return '&'+'amp;';
    if(c==='<') return '&'+'lt;';
    return '&'+'gt;';
  });
}
async function tick(){
  const data = await (await fetch('/api/state')).json();
  document.getElementById('cards').innerHTML = data.robots.map(r => `
    <article class="card">
      <div class="name">${esc(r.name)}</div>
      <div class="status">${esc(r.status)}</div>
      <div class="url">${esc(r.current_url || '—')}</div>
      <div class="nums">
        <span>в базе ${r.saved}</span>
        <span>в очереди ${r.queue}</span>
        <span>изменились ${r.updated}</span>
        <span>без изменений ${r.unchanged}</span>
        <span>ошибки ${r.errors}</span>
      </div>
    </article>`).join('');
  document.getElementById('rows').innerHTML = data.docs.map(d => `
    <tr><td>${esc(d.source)}</td><td>${esc(d.when)}</td><td>${esc(d.title)}</td><td>${esc(d.url)}</td></tr>`).join('');
}
tick(); setInterval(tick, 1000);
</script>
</body>
</html>
"""


def make_handler(store):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            return

        def do_GET(self):
            if self.path.startswith("/api/state"):
                with LOCK:
                    robots = []
                    for name, item in STATE.items():
                        robots.append({
                            "name": name,
                            "status": item.get("status", ""),
                            "current_url": item.get("current_url", ""),
                            "saved": item.get("saved", 0),
                            "queue": item.get("queue", 0),
                            "updated": item.get("updated", 0),
                            "unchanged": item.get("unchanged", 0),
                            "errors": item.get("errors", 0),
                        })
                docs = []
                for row in store.recent():
                    docs.append({
                        "source": row.get("source", ""),
                        "when": time.strftime("%H:%M:%S", time.localtime(row.get("crawled_at", 0))),
                        "title": row.get("title") or "",
                        "url": row.get("url") or row["_id"],
                    })
                body = json.dumps({"robots": robots, "docs": docs}, ensure_ascii=False).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            body = PAGE.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    return Handler


def main():
    if len(sys.argv) != 2:
        die("запуск: python crawler.py config.yaml")
    cfg_path = Path(sys.argv[1])
    if not cfg_path.exists():
        die(f"нет файла {cfg_path}")
    cfg = yaml.safe_load(cfg_path.read_text(encoding="utf-8"))
    db_cfg = cfg.get("db") or {}
    logic = cfg.get("logic") or {}
    robots = cfg.get("robots") or []
    if db_cfg.get("driver") != "mongodb":
        die("в db.driver должен быть mongodb")
    if not robots:
        die("в конфиге нет robots")
    if "delay" not in logic:
        die("в logic нет delay")
    store = connect(db_cfg.get("uri", "mongodb://127.0.0.1:27017"), db_cfg.get("name", "infopoisk"))
    for robot in robots:
        store.seed(robot)

    def stop(signum, frame):
        print("\nостановка. очередь остаётся в MongoDB, следующий запуск продолжит с этой страницы.")
        STOP.set()

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    port = int(logic.get("dashboard_port", 8765))
    server = ThreadingHTTPServer(("127.0.0.1", port), make_handler(store))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"роботы на экране: http://127.0.0.1:{port}")
    print(f"база: {db_cfg.get('name', 'infopoisk')} @ {db_cfg.get('uri', 'mongodb://127.0.0.1:27017')}")
    print(f"задержка: {logic.get('delay')} с, лимит: {logic.get('max_pages', 50000)} документов на робота")

    threads = []
    for robot in robots:
        thread = threading.Thread(target=robot_loop, args=(store, robot, logic), daemon=True)
        thread.start()
        threads.append(thread)
    try:
        while not STOP.is_set():
            time.sleep(0.3)
    finally:
        STOP.set()
        for thread in threads:
            thread.join(timeout=3)
        server.shutdown()
        print(f"в базе документов: {store.total()}")


if __name__ == "__main__":
    main()
