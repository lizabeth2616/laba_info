"""Юнит-тесты робота. MongoDB подменяется mongomock, сервер не нужен."""

import mongomock

from crawler import Store, links_from, normalize, title_of


def fresh():
    return Store(mongomock.MongoClient(), "infopoisk_test")


def test_normalize_strips_fragment_and_slash():
    url = normalize("https://www.sports.ru/news/#top", "www.sports.ru")
    assert url == "https://www.sports.ru/news"
    root = normalize("https://www.sports.ru/", "www.sports.ru")
    assert root == "https://www.sports.ru/"


def test_normalize_rejects_foreign_host_and_files():
    assert normalize("https://evil.test/a", "www.sports.ru") is None
    assert normalize("https://www.sports.ru/photo.jpg", "www.sports.ru") is None
    assert normalize("mailto:a@b.ru", "www.sports.ru") is None
    assert normalize("", "www.sports.ru") is None


def test_save_new_same_and_changed():
    store = fresh()
    assert store.save_document("https://www.sports.ru/a", "<html>1</html>", "sports", "один") == "new"
    first = store.docs.find_one({"_id": "https://www.sports.ru/a"})
    assert first["source"] == "sports"
    assert first["crawled_at"] == first["last_checked_at"]
    assert store.save_document("https://www.sports.ru/a", "<html>1</html>", "sports", "один") == "same"
    same = store.docs.find_one({"_id": "https://www.sports.ru/a"})
    assert same["crawled_at"] == first["crawled_at"]
    assert same["html"] == "<html>1</html>"
    assert store.save_document("https://www.sports.ru/a", "<html>2</html>", "sports", "два") == "changed"
    changed = store.docs.find_one({"_id": "https://www.sports.ru/a"})
    assert changed["html"] == "<html>2</html>"
    assert changed["title"] == "два"
    assert changed["crawled_at"] >= first["crawled_at"]
    assert store.total() == 1


def test_interrupted_page_returns_to_queue():
    client = mongomock.MongoClient()
    Store(client, "infopoisk_test")
    store = Store(client, "infopoisk_test")
    store.queue.insert_one({
        "_id": "https://www.sports.ru/cut",
        "robot": "sports",
        "depth": 1,
        "status": "inflight",
        "recrawl": 0,
    })
    restarted = Store(client, "infopoisk_test")
    job = restarted.claim("sports")
    assert job["url"] == "https://www.sports.ru/cut"
    assert job["depth"] == 1
    assert restarted.claim("sports") is None
    restarted.finish(job["id"], "pending")
    again = restarted.claim("sports")
    assert again["url"] == "https://www.sports.ru/cut"


def test_enqueue_does_not_duplicate():
    store = fresh()
    store.enqueue("sports", ["https://www.sports.ru/x", "https://www.sports.ru/x"], 1)
    assert store.queue.count_documents({"_id": "https://www.sports.ru/x"}) == 1
    store.enqueue("sports", ["https://www.sports.ru/x"], 2)
    row = store.queue.find_one({"_id": "https://www.sports.ru/x"})
    assert row["depth"] == 1
    assert row["status"] == "pending"


def test_recrawl_only_when_page_is_old_and_idle():
    store = fresh()
    store.save_document("https://www.sports.ru/old", "<html>a</html>", "sports", "старая")
    store.docs.update_one({"_id": "https://www.sports.ru/old"}, {"$set": {"last_checked_at": 10}})
    store.queue.insert_one({
        "_id": "https://www.sports.ru/old",
        "robot": "sports",
        "depth": 0,
        "status": "done",
        "recrawl": 0,
    })
    store.schedule_recrawl("sports", 100)
    row = store.queue.find_one({"_id": "https://www.sports.ru/old"})
    assert row["status"] == "pending"
    assert row["recrawl"] == 1
    store.schedule_recrawl("sports", 100)
    assert store.queue.count_documents({"status": "pending"}) == 1


def test_links_stay_on_domain_and_respect_depth():
    html = '<html><a href="/football">футбол</a><a href="https://other.test/x">чужой</a><a href="pic.png">файл</a></html>'
    links = links_from(html, "https://www.sports.ru/news", "www.sports.ru", 0, 2)
    assert links == ["https://www.sports.ru/football"]
    assert links_from(html, "https://www.sports.ru/news", "www.sports.ru", 2, 2) == []


def test_title_of_collapses_space():
    assert title_of("<html><title>  Зенит \n обыграл  </title></html>") == "Зенит обыграл"
    assert title_of("<html></html>") == ""
