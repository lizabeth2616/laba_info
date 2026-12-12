// Лаба 8. Булев поиск по индексу laba7.idx, без STL.
//   c++ -std=c++17 -O2 -o laba8 laba8.cpp
//   ./laba8 laba7.idx queries.txt
//   ./laba8 laba7.idx
// Пробел и && — И, || — ИЛИ, ! — НЕ, скобки. Лишние пробелы не мешают.
// Веб-страница: http://127.0.0.1:8080

#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static uint32_t ru32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t ru64(const unsigned char* p) {
    uint64_t x = 0;
    for (int i = 0; i < 8; i++) x |= (uint64_t)p[i] << (8 * i);
    return x;
}

static int is_letter(char32_t c) {
    return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') || (c >= U'А' && c <= U'я') || c == U'Ё' || c == U'ё';
}
static int is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }
static char32_t lower_cp(char32_t c) {
    if (c >= U'A' && c <= U'Z') return c - U'A' + U'a';
    if (c >= U'А' && c <= U'Я') return c - U'А' + U'а';
    if (c == U'Ё' || c == U'ё') return U'е';
    return c;
}
static void append_utf8(char* o, size_t* n, size_t cap, char32_t cp) {
    unsigned char b[4];
    int k = 0;
    if (cp < 0x80) b[k++] = (unsigned char)cp;
    else if (cp < 0x800) {
        b[k++] = (unsigned char)(0xC0 | (cp >> 6));
        b[k++] = (unsigned char)(0x80 | (cp & 63));
    } else {
        b[k++] = (unsigned char)(0xE0 | (cp >> 12));
        b[k++] = (unsigned char)(0x80 | ((cp >> 6) & 63));
        b[k++] = (unsigned char)(0x80 | (cp & 63));
    }
    if (*n + (size_t)k >= cap) return;
    for (int i = 0; i < k; i++) o[(*n)++] = (char)b[i];
    o[*n] = 0;
}
struct TokBuf { char* s; size_t n, cap; };
static void tb_add(TokBuf* t, char32_t c) {
    if (t->n + 4 >= t->cap) {
        t->cap = t->cap ? t->cap * 2 : 32;
        t->s = (char*)realloc(t->s, t->cap);
    }
    append_utf8(t->s, &t->n, t->cap, c);
}
struct StrArr { char** v; size_t n, cap; };
static void push_str(StrArr* a, const char* s) {
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 8;
        a->v = (char**)realloc(a->v, a->cap * sizeof(char*));
    }
    a->v[a->n++] = strdup(s);
}
static void tokenize(const char* text, StrArr* out) {
    const unsigned char* p = (const unsigned char*)text;
    TokBuf cur{nullptr, 0, 0};
    int prev_kind = 0;
    auto flush = [&]() {
        if (cur.n) push_str(out, cur.s);
        cur.n = 0;
        if (cur.s) cur.s[0] = 0;
        prev_kind = 0;
    };
    while (*p) {
        char32_t cp = *p;
        size_t step = 1;
        if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((p[0] & 31) << 6) | (p[1] & 63);
            step = 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
            step = 3;
        }
        cp = lower_cp(cp);
        int kind = is_letter(cp) ? 1 : is_digit(cp) ? 2 : 0;
        int glue = 0;
        if (cur.n && (cp == U'-' || cp == U':' || cp == U'/' || cp == U'.')) {
            const unsigned char* q = p + step;
            char32_t nx = *q;
            if ((*q & 0xE0) == 0xC0 && q[1]) nx = ((q[0] & 31) << 6) | (q[1] & 63);
            else if ((*q & 0xF0) == 0xE0 && q[1] && q[2]) nx = ((q[0] & 15) << 12) | ((q[1] & 63) << 6) | (q[2] & 63);
            nx = lower_cp(nx);
            if (cp == U'-' && prev_kind == 1 && is_letter(nx)) glue = 1;
            if ((cp == U':' || cp == U'/' || cp == U'.' || cp == U'-') && prev_kind == 2 && is_digit(nx)) glue = 1;
        }
        if (kind) {
            tb_add(&cur, cp);
            prev_kind = kind;
        } else if (glue) tb_add(&cur, cp);
        else flush();
        p += step;
    }
    flush();
    free(cur.s);
}

struct Doc { char* title; char* url; };
struct Term { char* text; uint32_t* ids; uint32_t n; };
struct Index {
    unsigned char* file;
    size_t flen;
    Doc* docs;
    uint32_t nd;
    Term* terms;
    uint32_t nt;
};

static int load_index(Index* ix, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    ix->file = (unsigned char*)malloc((size_t)sz);
    ix->flen = (size_t)sz;
    if (fread(ix->file, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        return 0;
    }
    fclose(f);
    if (sz < 64 || memcmp(ix->file, "BIDX", 4) != 0 || ru32(ix->file + 4) != 1) return 0;
    uint32_t nsec = ru32(ix->file + 12);
    uint64_t off1 = 0, len1 = 0, off2 = 0, len2 = 0;
    const unsigned char* cat = ix->file + 16;
    for (uint32_t i = 0; i < nsec; i++) {
        const unsigned char* e = cat + i * 24;
        if (e + 24 > ix->file + sz) return 0;
        uint32_t id = ru32(e);
        uint64_t off = ru64(e + 8);
        uint64_t len = ru64(e + 16);
        if (id == 1) { off1 = off; len1 = len; }
        if (id == 2) { off2 = off; len2 = len; }
    }
    if (!len1 || !len2 || off1 + len1 > (uint64_t)sz || off2 + len2 > (uint64_t)sz) return 0;
    const unsigned char* p = ix->file + off1;
    const unsigned char* end = p + len1;
    ix->nd = ru32(p);
    p += 4;
    ix->docs = (Doc*)calloc(ix->nd, sizeof(Doc));
    for (uint32_t i = 0; i < ix->nd; i++) {
        if (p + 4 > end) return 0;
        uint32_t lt = ru32(p);
        p += 4;
        if (p + lt + 4 > end) return 0;
        ix->docs[i].title = (char*)malloc(lt + 1);
        memcpy(ix->docs[i].title, p, lt);
        ix->docs[i].title[lt] = 0;
        p += lt;
        uint32_t lu = ru32(p);
        p += 4;
        if (p + lu > end) return 0;
        ix->docs[i].url = (char*)malloc(lu + 1);
        memcpy(ix->docs[i].url, p, lu);
        ix->docs[i].url[lu] = 0;
        p += lu;
    }
    p = ix->file + off2;
    end = p + len2;
    ix->nt = ru32(p);
    p += 4;
    ix->terms = (Term*)calloc(ix->nt, sizeof(Term));
    for (uint32_t i = 0; i < ix->nt; i++) {
        if (p + 4 > end) return 0;
        uint32_t lt = ru32(p);
        p += 4;
        if (p + lt + 4 > end) return 0;
        ix->terms[i].text = (char*)malloc(lt + 1);
        memcpy(ix->terms[i].text, p, lt);
        ix->terms[i].text[lt] = 0;
        p += lt;
        uint32_t df = ru32(p);
        p += 4;
        if (p + df * 4 > end) return 0;
        ix->terms[i].n = df;
        ix->terms[i].ids = (uint32_t*)malloc(df * sizeof(uint32_t));
        for (uint32_t k = 0; k < df; k++) {
            ix->terms[i].ids[k] = ru32(p);
            p += 4;
        }
    }
    return 1;
}

static Term* find_term(Index* ix, const char* s) {
    uint32_t lo = 0, hi = ix->nt;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(s, ix->terms[mid].text);
        if (c == 0) return &ix->terms[mid];
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return nullptr;
}

struct Post { uint32_t* ids; uint32_t n; };
static Post post_new(uint32_t* ids, uint32_t n) { return Post{ids, n}; }
static Post post_and(Post a, Post b) {
    uint32_t* o = (uint32_t*)malloc((a.n < b.n ? a.n : b.n) * sizeof(uint32_t) + 4);
    uint32_t n = 0, i = 0, j = 0;
    while (i < a.n && j < b.n) {
        if (a.ids[i] == b.ids[j]) {
            o[n++] = a.ids[i];
            i++;
            j++;
        } else if (a.ids[i] < b.ids[j]) i++;
        else j++;
    }
    free(a.ids);
    free(b.ids);
    return post_new(o, n);
}
static Post post_or(Post a, Post b) {
    uint32_t* o = (uint32_t*)malloc((a.n + b.n) * sizeof(uint32_t) + 4);
    uint32_t n = 0, i = 0, j = 0;
    while (i < a.n || j < b.n) {
        uint32_t v;
        if (j >= b.n || (i < a.n && a.ids[i] < b.ids[j])) v = a.ids[i++];
        else if (i >= a.n || b.ids[j] < a.ids[i]) v = b.ids[j++];
        else {
            v = a.ids[i];
            i++;
            j++;
        }
        if (!n || o[n - 1] != v) o[n++] = v;
    }
    free(a.ids);
    free(b.ids);
    return post_new(o, n);
}
static Post post_not(Index* ix, Post a) {
    uint32_t* o = (uint32_t*)malloc(ix->nd * sizeof(uint32_t) + 4);
    uint32_t n = 0, j = 0;
    for (uint32_t d = 0; d < ix->nd; d++) {
        if (j < a.n && a.ids[j] == d) j++;
        else o[n++] = d;
    }
    free(a.ids);
    return post_new(o, n);
}
static Post post_term(Index* ix, const char* w) {
    Term* t = find_term(ix, w);
    uint32_t* o = (uint32_t*)malloc((t ? t->n : 0) * sizeof(uint32_t) + 4);
    uint32_t n = t ? t->n : 0;
    for (uint32_t i = 0; i < n; i++) o[i] = t->ids[i];
    return post_new(o, n);
}

enum { T_WORD, T_AND, T_OR, T_NOT, T_LP, T_RP, T_END };
struct Qt { int type; char* word; };
static int is_value(int t) { return t == T_WORD || t == T_RP; }

static int lex(const char* q, Qt* tok, int max) {
    int n = 0;
    const char* p = q;
    while (*p && n + 2 < max) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        int type = T_WORD;
        char* word = nullptr;
        if (*p == '(') { type = T_LP; p++; }
        else if (*p == ')') { type = T_RP; p++; }
        else if (*p == '!') { type = T_NOT; p++; }
        else if (*p == '&') { type = T_AND; p++; if (*p == '&') p++; }
        else if (*p == '|') { type = T_OR; p++; if (*p == '|') p++; }
        else {
            const char* s = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '(' && *p != ')' && *p != '!' && *p != '&' && *p != '|') p++;
            char* chunk = (char*)malloc((size_t)(p - s) + 1);
            memcpy(chunk, s, (size_t)(p - s));
            chunk[p - s] = 0;
            StrArr parts{};
            tokenize(chunk, &parts);
            free(chunk);
            for (size_t i = 0; i < parts.n && n + 2 < max; i++) {
                if (n && is_value(tok[n - 1].type)) {
                    tok[n].type = T_AND;
                    tok[n].word = nullptr;
                    n++;
                }
                tok[n].type = T_WORD;
                tok[n].word = parts.v[i];
                n++;
            }
            free(parts.v);
            continue;
        }
        if ((type == T_WORD || type == T_LP || type == T_NOT) && n && is_value(tok[n - 1].type)) {
            tok[n].type = T_AND;
            tok[n].word = nullptr;
            n++;
        }
        if ((type == T_AND || type == T_OR) && (n == 0 || tok[n - 1].type == T_AND || tok[n - 1].type == T_OR || tok[n - 1].type == T_LP))
            continue;
        tok[n].type = type;
        tok[n].word = word;
        n++;
    }
    tok[n].type = T_END;
    tok[n].word = nullptr;
    return n;
}

struct Parser { Index* ix; Qt* tok; int pos; };
static Post parse_or(Parser* p);
static Post parse_and(Parser* p);
static Post parse_not(Parser* p);
static Post parse_or(Parser* p) {
    Post a = parse_and(p);
    while (p->tok[p->pos].type == T_OR) {
        p->pos++;
        a = post_or(a, parse_and(p));
    }
    return a;
}
static Post parse_and(Parser* p) {
    Post a = parse_not(p);
    while (p->tok[p->pos].type == T_AND) {
        p->pos++;
        a = post_and(a, parse_not(p));
    }
    return a;
}
static Post parse_not(Parser* p) {
    if (p->tok[p->pos].type == T_NOT) {
        p->pos++;
        return post_not(p->ix, parse_not(p));
    }
    if (p->tok[p->pos].type == T_LP) {
        p->pos++;
        Post a = parse_or(p);
        if (p->tok[p->pos].type == T_RP) p->pos++;
        return a;
    }
    if (p->tok[p->pos].type == T_WORD) {
        Post a = post_term(p->ix, p->tok[p->pos].word);
        p->pos++;
        return a;
    }
    return post_new((uint32_t*)malloc(4), 0);
}
static Post search_query(Index* ix, const char* q) {
    Qt tok[512];
    lex(q, tok, 512);
    Parser p{ix, tok, 0};
    Post a = parse_or(&p);
    for (int i = 0; tok[i].type != T_END; i++) free(tok[i].word);
    return a;
}

static void print_hits(Index* ix, const char* q, Post a, double ms) {
    printf("запрос: %s\nнайдено: %u за %.3f мс\n", q, a.n, ms);
    uint32_t lim = a.n < 20 ? a.n : 20;
    for (uint32_t i = 0; i < lim; i++) {
        uint32_t id = a.ids[i];
        printf("%u\t%s\t%s\n", id, ix->docs[id].title, ix->docs[id].url);
    }
    if (a.n > lim) printf("... ещё %u\n", a.n - lim);
    printf("\n");
}

static char* url_decode(const char* s, size_t n) {
    char* o = (char*)malloc(n + 1);
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+' ) o[w++] = ' ';
        else if (s[i] == '%' && i + 2 < n) {
            int h = 0;
            for (int k = 1; k <= 2; k++) {
                char c = s[i + k];
                h <<= 4;
                if (c >= '0' && c <= '9') h += c - '0';
                else if (c >= 'a' && c <= 'f') h += c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') h += c - 'A' + 10;
            }
            o[w++] = (char)h;
            i += 2;
        } else o[w++] = s[i];
    }
    o[w] = 0;
    return o;
}

struct Buf { char* s; size_t n, cap; };
static void bput(Buf* b, const char* t) {
    size_t L = strlen(t);
    if (b->n + L + 1 >= b->cap) {
        b->cap = (b->n + L + 1) * 2;
        b->s = (char*)realloc(b->s, b->cap);
    }
    memcpy(b->s + b->n, t, L);
    b->n += L;
    b->s[b->n] = 0;
}
static void besc(Buf* b, const char* t) {
    for (const unsigned char* p = (const unsigned char*)t; *p; p++) {
        if (*p == '&') {
            char s[] = {'&', 'a', 'm', 'p', ';', 0};
            bput(b, s);
        } else if (*p == '<') {
            char s[] = {'&', 'l', 't', ';', 0};
            bput(b, s);
        } else if (*p == '>') {
            char s[] = {'&', 'g', 't', ';', 0};
            bput(b, s);
        } else if (*p == '"') {
            char s[] = {'&', 'q', 'u', 'o', 't', ';', 0};
            bput(b, s);
        } else {
            char c[2] = {(char)*p, 0};
            bput(b, c);
        }
    }
}
static void burl(Buf* b, const char* t) {
    for (const unsigned char* p = (const unsigned char*)t; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == ' ') {
            char c[2] = {*p == ' ' ? '+' : (char)*p, 0};
            bput(b, c);
        } else {
            char h[8];
            snprintf(h, sizeof h, "%%%02X", *p);
            bput(b, h);
        }
    }
}

static void page(Buf* b, Index* ix, const char* q, int searched, uint32_t start) {
    bput(b, "<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Булев поиск</title><style>"
            "body{margin:0;background:#121510;color:#f3ecd8;font-family:Georgia,serif}"
            "header,section{padding:22px 32px}h1{font-weight:normal;margin:0 0 12px}"
            "input[type=text]{width:min(640px,80%);padding:8px 10px;font-size:18px;background:#1c2418;color:#f3ecd8;border:1px solid #3c4932}"
            "button{padding:8px 14px;font-size:18px;background:#d7e37a;border:0}"
            "li{margin:10px 0}a{color:#d7e37a} .u{color:#b7ad96;font-family:ui-monospace,monospace;font-size:13px}"
            "</style></head><body><header><h1>Булев поиск</h1>"
            "<form action=\"/search\" method=\"get\"><input type=\"text\" name=\"q\" value=\"");
    if (q) besc(b, q);
    bput(b, "\"><input type=\"hidden\" name=\"start\" value=\"0\"> <button>найти</button></form>"
            "<p>Пробел или && — И, || — ИЛИ, ! — НЕ. Скобки работают.</p></header>");
    if (searched) {
        timespec t0{}, t1{};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        Post a = search_query(ix, q ? q : "");
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        char line[160];
        snprintf(line, sizeof line, "<section><p>найдено %u за %.3f мс</p><ol start=\"%u\">", a.n, ms, start + 1);
        bput(b, line);
        uint32_t from = start < a.n ? start : a.n;
        uint32_t to = from + 50 < a.n ? from + 50 : a.n;
        for (uint32_t i = from; i < to; i++) {
            Doc* d = &ix->docs[a.ids[i]];
            bput(b, "<li><a href=\"");
            besc(b, d->url[0] ? d->url : "#");
            bput(b, "\">");
            besc(b, d->title);
            bput(b, "</a><div class=\"u\">");
            besc(b, d->url);
            bput(b, "</div></li>");
        }
        bput(b, "</ol>");
        if (to < a.n) {
            bput(b, "<p><a href=\"/search?start=");
            snprintf(line, sizeof line, "%u&q=", to);
            bput(b, line);
            burl(b, q ? q : "");
            bput(b, "\">следующие 50</a></p>");
        }
        bput(b, "</section>");
        free(a.ids);
    }
    bput(b, "</body></html>");
}

static void serve(Index* ix) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof opt);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (sockaddr*)&addr, sizeof addr) != 0) {
        perror("bind");
        return;
    }
    listen(srv, 16);
    printf("страница поиска: http://127.0.0.1:8080\n");
    for (;;) {
        int c = accept(srv, nullptr, nullptr);
        if (c < 0) continue;
        char req[8192];
        ssize_t got = read(c, req, sizeof req - 1);
        if (got <= 0) { close(c); continue; }
        req[got] = 0;
        char* path = req;
        if (strncmp(req, "GET ", 4) == 0) path = req + 4;
        char* sp = strchr(path, ' ');
        if (sp) *sp = 0;
        char* q = nullptr;
        uint32_t start = 0;
        int searched = 0;
        char* qm = strchr(path, '?');
        if (qm) {
            *qm = 0;
            char* args = qm + 1;
            while (*args) {
                char* amp = strchr(args, '&');
                if (amp) *amp = 0;
                if (strncmp(args, "q=", 2) == 0) {
                    q = url_decode(args + 2, strlen(args + 2));
                    searched = 1;
                } else if (strncmp(args, "start=", 6) == 0) start = (uint32_t)atoi(args + 6);
                if (!amp) break;
                args = amp + 1;
            }
        }
        if (strcmp(path, "/search") != 0) searched = 0;
        Buf b{nullptr, 0, 0};
        page(&b, ix, q, searched, start);
        char hdr[128];
        snprintf(hdr, sizeof hdr, "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", b.n);
        send(c, hdr, strlen(hdr), 0);
        send(c, b.s, b.n, 0);
        free(b.s);
        free(q);
        close(c);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "запуск: ./laba8 laba7.idx [queries.txt]\nбез файла запросов открывается страница http://127.0.0.1:8080\n");
        return 2;
    }
    Index ix{};
    if (!load_index(&ix, argv[1])) {
        fprintf(stderr, "не прочитать индекс %s\n", argv[1]);
        return 1;
    }
    printf("индекс: документов %u, термов %u\n", ix.nd, ix.nt);
    if (argc >= 3) {
        FILE* f = fopen(argv[2], "rb");
        if (!f) {
            fprintf(stderr, "не открыть %s\n", argv[2]);
            return 1;
        }
        char* line = nullptr;
        size_t cap = 0;
        while (getline(&line, &cap, f) != -1) {
            size_t L = strlen(line);
            while (L && (line[L - 1] == '\n' || line[L - 1] == '\r')) line[--L] = 0;
            if (!L) continue;
            timespec t0{}, t1{};
            clock_gettime(CLOCK_MONOTONIC, &t0);
            Post a = search_query(&ix, line);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
            print_hits(&ix, line, a, ms);
            free(a.ids);
        }
        free(line);
        fclose(f);
        return 0;
    }
    serve(&ix);
    return 0;
}
