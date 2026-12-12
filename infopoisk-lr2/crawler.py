#!/usr/bin/env python3
"""Поисковый робот. Единственный аргумент — путь к YAML-конфигу."""

import hashlib
import json
import signal
import sqlite3
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urldefrag, urljoin, urlparse

import requests
import yaml
from bs4 import BeautifulSoup

SKIP_EXT = (
    ".jpg", ".jpeg", ".png", ".gif", ".webp", ".svg", ".ico",
    ".pdf", ".zip", ".mp4", ".css", ".js", ".woff", ".woff2",
)

STOP = threading.Event()
LOCK = threading.Lock()
DB_LOCK = threading.Lock()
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


def connect(path):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    db = sqlite3.connect(path, timeout=30, check_same_thread=False)
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("""
        CREATE TABLE IF NOT EXISTS documents (
            url TEXT PRIMARY KEY,
            html TEXT NOT NULL,
            source TEXT NOT NULL,
            crawled_at INTEGER NOT NULL,
            content_hash TEXT NOT NULL,
            last_checked_at INTEGER NOT NULL,
            title TEXT
        )
    """)
    db.execute("""
        CREATE TABLE IF NOT EXISTS queue (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            robot TEXT NOT NULL,
            url TEXT NOT NULL UNIQUE,
            depth INTEGER NOT NULL,
            status TEXT NOT NULL,
            recrawl INTEGER NOT NULL DEFAULT 0
        )
    """)
    # Прерванная страница снова становится следующей.
    db.execute("UPDATE queue SET status='pending' WHERE status='inflight'")
    db.commit()
    return db


def seed(db, robot):
    url = normalize(robot["start_url"], robot["domain"])
    if not url:
        return
    with DB_LOCK:
        db.execute(
            "INSERT OR IGNORE INTO queue(robot, url, depth, status, recrawl) VALUES(?,?,?,?,0)",
            (robot["name"], url, 0, "pending"),
        )
        db.commit()


def claim(db, robot_name, only_recrawl=False):
    with DB_LOCK:
        db.execute("BEGIN IMMEDIATE")
        sql = "SELECT id, url, depth, recrawl FROM queue WHERE robot=? AND status='pending'"
        if only_recrawl:
            sql += " AND recrawl=1"
        sql += " ORDER BY id LIMIT 1"
        row = db.execute(sql, (robot_name,)).fetchone()
        if not row:
            db.commit()
            return None
        db.execute("UPDATE queue SET status='inflight' WHERE id=?", (row[0],))
        db.commit()
        return {"id": row[0], "url": row[1], "depth": row[2], "recrawl": row[3]}


def finish(db, job_id, status):
    with DB_LOCK:
        db.execute("UPDATE queue SET status=? WHERE id=?", (status, job_id))
        db.commit()


def enqueue(db, robot_name, urls, depth):
    with DB_LOCK:
        for url in urls:
            db.execute(
                "INSERT OR IGNORE INTO queue(robot, url, depth, status, recrawl) VALUES(?,?,?,?,0)",
                (robot_name, url, depth, "pending"),
            )
        db.commit()


def schedule_recrawl(db, robot_name, older_than):
    with DB_LOCK:
        rows = db.execute(
            """
            SELECT d.url FROM documents d
            WHERE d.source=? AND d.last_checked_at < ?
              AND d.url NOT IN (SELECT url FROM queue WHERE status IN ('pending','inflight'))
            ORDER BY d.last_checked_at
            LIMIT 1
            """,
            (robot_name, older_than),
        ).fetchall()
        for (url,) in rows:
            db.execute(
                """
                INSERT INTO queue(robot, url, depth, status, recrawl) VALUES(?,?,0,'pending',1)
                ON CONFLICT(url) DO UPDATE SET status='pending', recrawl=1
                WHERE queue.status='done'
                """,
                (robot_name, url),
            )
        db.commit()


def save_document(db, url, html, source, title):
    digest = hashlib.sha256(html.encode("utf-8", "replace")).hexdigest()
    now = int(time.time())
    with DB_LOCK:
        row = db.execute("SELECT content_hash FROM documents WHERE url=?", (url,)).fetchone()
        if row is None:
            db.execute(
                "INSERT INTO documents(url, html, source, crawled_at, content_hash, last_checked_at, title) VALUES(?,?,?,?,?,?,?)",
                (url, html, source, now, digest, now, title),
            )
            db.commit()
            return "new"
        if row[0] == digest:
            db.execute("UPDATE documents SET last_checked_at=? WHERE url=?", (now, url))
            db.commit()
            return "same"
        db.execute(
            "UPDATE documents SET html=?, crawled_at=?, content_hash=?, last_checked_at=?, title=? WHERE url=?",
            (html, now, digest, now, title, url),
        )
        db.commit()
        return "changed"


def counts(db, robot_name):
    with DB_LOCK:
        docs = db.execute("SELECT COUNT(*) FROM documents WHERE source=?", (robot_name,)).fetchone()[0]
        pending = db.execute(
            "SELECT COUNT(*) FROM queue WHERE robot=? AND status='pending'", (robot_name,)
        ).fetchone()[0]
        return docs, pending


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


def robot_loop(db, robot, logic):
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
        docs, pending = counts(db, name)
        set_state(name, saved=docs, queue=pending)
        schedule_recrawl(db, name, int(time.time()) - recrawl_every)
        only_recrawl = docs >= max_pages
        if only_recrawl:
            set_state(name, status="лимит, только переобход")
        job = claim(db, name, only_recrawl=only_recrawl)
        if not job:
            set_state(name, status="ждёт очередь" if not only_recrawl else "лимит документов", current_url="")
            if STOP.wait(delay):
                break
            continue
        set_state(name, status="переобход" if job["recrawl"] else "качает", current_url=job["url"])
        html, err = fetch(session, job["url"], timeout=15)
        if STOP.is_set() and html is None:
            finish(db, job["id"], "pending")
            break
        if err:
            # сетевую ошибку вернём в очередь, постоянный HTTP-код пропускаем
            finish(db, job["id"], "pending" if not err.startswith("HTTP") else "done")
            with LOCK:
                STATE[name]["errors"] = STATE[name].get("errors", 0) + 1
            set_state(name, status=f"повтор: {err}", current_url=job["url"])
            if STOP.wait(delay):
                break
            continue
        kind = save_document(db, job["url"], html, name, title_of(html))
        finish(db, job["id"], "done")
        if not job["recrawl"]:
            enqueue(db, name, links_from(html, job["url"], domain, job["depth"], max_depth), job["depth"] + 1)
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
  <p class="note">Каждый робот берёт свой следующий URL из базы. Остановка не стирает очередь: следующий запуск продолжает с той же страницы. Уже сохранённая страница перезаписывается только если изменился HTML.</p>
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


def make_handler(db):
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
                with DB_LOCK:
                    rows = db.execute(
                        "SELECT source, crawled_at, title, url FROM documents ORDER BY crawled_at DESC LIMIT 12"
                    ).fetchall()
                docs = [{
                    "source": r[0],
                    "when": time.strftime("%H:%M:%S", time.localtime(r[1])),
                    "title": r[2] or "",
                    "url": r[3],
                } for r in rows]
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
    if db_cfg.get("driver", "sqlite") != "sqlite":
        die("в этой версии db.driver должен быть sqlite")
    if not robots:
        die("в конфиге нет robots")
    if "delay" not in logic:
        die("в logic нет delay")
    db = connect(db_cfg.get("path", "data/crawler.db"))
    for robot in robots:
        seed(db, robot)

    def stop(signum, frame):
        print("\nостановка. очередь остаётся в базе, следующий запуск продолжит с этой страницы.")
        STOP.set()

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)

    port = int(logic.get("dashboard_port", 8765))
    server = ThreadingHTTPServer(("127.0.0.1", port), make_handler(db))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"роботы на экране: http://127.0.0.1:{port}")
    print(f"задержка: {logic.get('delay')} с, лимит: {logic.get('max_pages', 50000)} документов на робота")

    threads = []
    for robot in robots:
        thread = threading.Thread(target=robot_loop, args=(db, robot, logic), daemon=True)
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
        total = db.execute("SELECT COUNT(*) FROM documents").fetchone()[0]
        print(f"в базе документов: {total}")


if __name__ == "__main__":
    main()
