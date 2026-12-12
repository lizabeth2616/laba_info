// Лаба 7. Булев индекс, свой бинарный формат, без STL.
//   c++ -std=c++17 -O2 -o laba7 laba7.cpp
//   ./laba7 corpus.jsonl laba7.idx
//   ./laba7 corpus.jsonl laba7.idx all
//
// Файл little-endian:
//   0..3     magic 42 49 44 58  ('B''I''D''X')
//   4..7     uint32 version = 1
//   8..11    uint32 flags = 0
//  12..15    uint32 section_count
//  далее каталог секций, по 24 байта:
//            uint32 id, uint32 reserved, uint64 offset, uint64 length
//  id 1 — прямой индекс: uint32 n, затем для каждого документа
//            uint32 title_len, title, uint32 url_len, url
//  id 2 — словарь и постинги, термы по возрастанию strcmp:
//            uint32 term_count, затем
//            uint32 term_len, term, uint32 df, uint32 doc_id[df]
//  Неизвестные id читатель пропускает: формат расширяется новой секцией.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

static uint32_t ru32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wu32(FILE* f, uint32_t x) {
    unsigned char b[4] = {(unsigned char)x, (unsigned char)(x >> 8), (unsigned char)(x >> 16), (unsigned char)(x >> 24)};
    fwrite(b, 1, 4, f);
}
static void wu64(FILE* f, uint64_t x) {
    for (int i = 0; i < 8; i++) {
        unsigned char b = (unsigned char)(x >> (8 * i));
        fwrite(&b, 1, 1, f);
    }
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

struct TokBuf {
    char* s;
    size_t n, cap;
};
static void tb_add(TokBuf* t, char32_t c) {
    if (t->n + 4 >= t->cap) {
        t->cap = t->cap ? t->cap * 2 : 32;
        t->s = (char*)realloc(t->s, t->cap);
    }
    append_utf8(t->s, &t->n, t->cap, c);
}

struct StrArr {
    char** v;
    size_t n, cap;
};
static void push_str(StrArr* a, const char* s) {
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 16;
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
            if (cp != U'-' && prev_kind == 2 && is_digit(nx)) glue = 1;
            if (cp == U'-' && prev_kind == 2 && is_digit(nx)) glue = 1;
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

static char* json_string(const char* line, const char* key) {
    char pat[80];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char* p = strstr(line, pat);
    if (!p) return nullptr;
    p = strchr(p + strlen(pat), ':');
    if (!p) return nullptr;
    p++;
    while (*p == ' ') p++;
    if (*p != '"') return nullptr;
    p++;
    size_t cap = 64, n = 0;
    char* o = (char*)malloc(cap);
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char e = *p++;
            if (e == 'n') ch = '\n';
            else if (e == 't') ch = '\t';
            else if (e == 'u' && p[0] && p[1] && p[2] && p[3]) {
                int cp = 0;
                for (int k = 0; k < 4; k++) {
                    char h = *p++;
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp += h - '0';
                    else if (h >= 'a' && h <= 'f') cp += h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') cp += h - 'A' + 10;
                }
                if (n + 4 >= cap) {
                    cap *= 2;
                    o = (char*)realloc(o, cap);
                }
                append_utf8(o, &n, cap, (char32_t)cp);
                continue;
            } else ch = e;
        }
        if (n + 2 >= cap) {
            cap *= 2;
            o = (char*)realloc(o, cap);
        }
        o[n++] = ch;
    }
    o[n] = 0;
    return o;
}

static size_t u8len(const char* s) {
    size_t n = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++)
        if ((*p & 0xC0) != 0x80) n++;
    return n;
}

struct Ent {
    char* term;
    uint32_t* ids;
    uint32_t n, cap;
};
struct Map {
    Ent* tab;
    size_t cap, used;
};

static uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}
static void map_init(Map* m) {
    m->cap = 1024;
    m->used = 0;
    m->tab = (Ent*)calloc(m->cap, sizeof(Ent));
}
static void map_put_move(Map* m, Ent e) {
    size_t i = fnv(e.term) % m->cap;
    while (m->tab[i].term) i = (i + 1) % m->cap;
    m->tab[i] = e;
    m->used++;
}
static void map_grow(Map* m) {
    Ent* old = m->tab;
    size_t oc = m->cap;
    m->cap *= 2;
    m->tab = (Ent*)calloc(m->cap, sizeof(Ent));
    m->used = 0;
    for (size_t i = 0; i < oc; i++)
        if (old[i].term) map_put_move(m, old[i]);
    free(old);
}
static void map_add(Map* m, const char* term, uint32_t doc) {
    if ((m->used + 1) * 10 >= m->cap * 7) map_grow(m);
    size_t i = fnv(term) % m->cap;
    for (;;) {
        if (!m->tab[i].term) {
            Ent e;
            e.term = strdup(term);
            e.cap = 4;
            e.n = 0;
            e.ids = (uint32_t*)malloc(e.cap * sizeof(uint32_t));
            m->tab[i] = e;
            m->used++;
        }
        if (strcmp(m->tab[i].term, term) == 0) {
            Ent* e = &m->tab[i];
            if (e->n && e->ids[e->n - 1] == doc) return;
            if (e->n == e->cap) {
                e->cap *= 2;
                e->ids = (uint32_t*)realloc(e->ids, e->cap * sizeof(uint32_t));
            }
            e->ids[e->n++] = doc;
            return;
        }
        i = (i + 1) % m->cap;
    }
}

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}
static int cmp_ent(const void* a, const void* b) {
    const Ent* x = *(const Ent* const*)a;
    const Ent* y = *(const Ent* const*)b;
    return strcmp(x->term, y->term);
}
static int cmp_df(const void* a, const void* b) {
    const Ent* x = *(const Ent* const*)a;
    const Ent* y = *(const Ent* const*)b;
    if (x->n != y->n) return (y->n > x->n) - (y->n < x->n);
    return strcmp(x->term, y->term);
}

struct Doc {
    char* title;
    char* url;
};

static void clip_spaces(char* s) {
    for (char* p = s; *p; p++)
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "запуск: ./laba7 corpus.jsonl [laba7.idx] [all]\n");
        return 2;
    }
    const char* out_path = argc >= 3 ? argv[2] : "laba7.idx";
    int dump_all = argc >= 4 && strcmp(argv[3], "all") == 0;
    FILE* in = fopen(argv[1], "rb");
    if (!in) {
        fprintf(stderr, "не открыть %s\n", argv[1]);
        return 1;
    }

    Map map;
    map_init(&map);
    Doc* docs = nullptr;
    size_t nd = 0, dcap = 0;
    uint64_t token_n = 0, token_chars = 0, text_bytes = 0;
    timespec t0{}, t1{};
    clock_gettime(CLOCK_MONOTONIC, &t0);

    char* line = nullptr;
    size_t lcap = 0;
    while (getline(&line, &lcap, in) != -1) {
        char* title = json_string(line, "title");
        char* url = json_string(line, "url");
        char* text = json_string(line, "text");
        if (!title) title = strdup("");
        if (!url) url = strdup("");
        if (!text) text = strdup("");
        clip_spaces(title);
        if (!title[0] && text[0]) {
            free(title);
            title = strdup(text);
            if (strlen(title) > 80) title[80] = 0;
        }
        if (!title[0] && !text[0]) {
            free(title);
            free(url);
            free(text);
            continue;
        }
        if (nd == dcap) {
            dcap = dcap ? dcap * 2 : 256;
            docs = (Doc*)realloc(docs, dcap * sizeof(Doc));
        }
        docs[nd].title = title;
        docs[nd].url = url;
        text_bytes += strlen(text) + strlen(title);
        StrArr toks{};
        tokenize(title, &toks);
        tokenize(text, &toks);
        for (size_t i = 0; i < toks.n; i++) {
            token_n++;
            token_chars += u8len(toks.v[i]);
            map_add(&map, toks.v[i], (uint32_t)nd);
            free(toks.v[i]);
        }
        free(toks.v);
        free(text);
        nd++;
        if (nd % 10000 == 0) fprintf(stderr, "документов %zu\n", nd);
    }
    free(line);
    fclose(in);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double sec = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;

    Ent** arr = (Ent**)malloc(map.used * sizeof(Ent*));
    size_t nt = 0;
    uint64_t term_chars = 0, postings = 0;
    for (size_t i = 0; i < map.cap; i++) {
        if (!map.tab[i].term) continue;
        qsort(map.tab[i].ids, map.tab[i].n, sizeof(uint32_t), cmp_u32);
        uint32_t w = 0;
        for (uint32_t k = 0; k < map.tab[i].n; k++)
            if (!w || map.tab[i].ids[k] != map.tab[i].ids[w - 1]) map.tab[i].ids[w++] = map.tab[i].ids[k];
        map.tab[i].n = w;
        term_chars += u8len(map.tab[i].term);
        postings += w;
        arr[nt++] = &map.tab[i];
    }
    qsort(arr, nt, sizeof(Ent*), cmp_ent);

    FILE* out = fopen(out_path, "wb+");
    if (!out) {
        fprintf(stderr, "не записать %s\n", out_path);
        return 1;
    }
    for (int i = 0; i < 64; i++) fputc(0, out);
    long s1 = ftell(out);
    wu32(out, (uint32_t)nd);
    for (size_t i = 0; i < nd; i++) {
        uint32_t lt = (uint32_t)strlen(docs[i].title);
        uint32_t lu = (uint32_t)strlen(docs[i].url);
        wu32(out, lt);
        fwrite(docs[i].title, 1, lt, out);
        wu32(out, lu);
        fwrite(docs[i].url, 1, lu, out);
    }
    long e1 = ftell(out);
    long s2 = e1;
    wu32(out, (uint32_t)nt);
    for (size_t i = 0; i < nt; i++) {
        uint32_t lt = (uint32_t)strlen(arr[i]->term);
        wu32(out, lt);
        fwrite(arr[i]->term, 1, lt, out);
        wu32(out, arr[i]->n);
        for (uint32_t k = 0; k < arr[i]->n; k++) wu32(out, arr[i]->ids[k]);
    }
    long e2 = ftell(out);
    fseek(out, 0, SEEK_SET);
    fputc('B', out);
    fputc('I', out);
    fputc('D', out);
    fputc('X', out);
    wu32(out, 1);
    wu32(out, 0);
    wu32(out, 2);
    wu32(out, 1);
    wu32(out, 0);
    wu64(out, (uint64_t)s1);
    wu64(out, (uint64_t)(e1 - s1));
    wu32(out, 2);
    wu32(out, 0);
    wu64(out, (uint64_t)s2);
    wu64(out, (uint64_t)(e2 - s2));
    fseek(out, 0, SEEK_SET);
    unsigned char head[64];
    fread(head, 1, 64, out);
    fclose(out);

    printf("бинарный индекс: %s, %ld байт\n", out_path, e2);
    printf("байты 0-15:");
    for (int i = 0; i < 16; i++) printf(" %02x", head[i]);
    printf("\n");
    printf("  0-3   magic BIDX\n");
    printf("  4-7   version %u\n", ru32(head + 4));
    printf("  8-11  flags %u\n", ru32(head + 8));
    printf(" 12-15  секций %u\n", ru32(head + 12));
    printf("секция 1 прямой индекс, смещение %ld, длина %ld\n", s1, e1 - s1);
    printf("секция 2 словарь и постинги, смещение %ld, длина %ld\n", s2, e2 - s2);
    printf("документов: %zu\n", nd);
    printf("термов: %zu\n", nt);
    printf("вхождений в постингах: %llu\n", (unsigned long long)postings);
    printf("средняя длина терма: %.3f\n", nt ? (double)term_chars / (double)nt : 0);
    printf("средняя длина токена: %.3f\n", token_n ? (double)token_chars / (double)token_n : 0);
    printf("терм длиннее токена, потому что короткий союз в словаре один, а среди токенов он повторяется сотни тысяч раз. Редкие фамилии тянут среднюю длину терма вверх.\n");
    printf("время индексации: %.3f с\n", sec);
    if (nd && sec > 0) {
        printf("на документ: %.4f мс\n", sec * 1000.0 / (double)nd);
        printf("на килобайт текста: %.4f мс\n", text_bytes ? sec * 1000.0 / (text_bytes / 1024.0) : 0);
        printf("документов в секунду: %.0f\n", nd / sec);
    }
    printf("сортировка: qsort по термам и по номерам документов. Плюс: в среднем n log n и почти без дополнительной памяти. Минус: худший случай n^2, порядок не устойчивый.\n");
    printf("память: весь словарь живёт в оперативке. В 10 раз больше ещё поместится и время вырастет примерно в 10 раз. В 100 и в 1000 раз хеш-таблица перестанет влезать, понадобится сортировка блоков на диске.\n");

    printf("\nпрямой индекс (номер, заголовок, ссылка)\n");
    size_t show_d = dump_all ? nd : (nd < 20 ? nd : 20);
    for (size_t i = 0; i < show_d; i++)
        printf("%6zu | %s | %s\n", i, docs[i].title, docs[i].url);
    if (show_d < nd) printf("... ещё %zu документов в секции 1\n", nd - show_d);

    printf("\nобратный индекс (терм, df, номера документов)\n");
    size_t show_t = dump_all ? nt : (nt < 40 ? nt : 40);
    for (size_t i = 0; i < show_t; i++) {
        printf("%-24s %6u |", arr[i]->term, arr[i]->n);
        uint32_t lim = arr[i]->n < 8 ? arr[i]->n : 8;
        for (uint32_t k = 0; k < lim; k++) printf(" %u", arr[i]->ids[k]);
        if (lim < arr[i]->n) printf(" ...");
        printf("\n");
    }
    if (show_t < nt) printf("... ещё %zu термов. Полный список: ./laba7 %s %s all\n", nt - show_t, argv[1], out_path);

    Ent** bydf = (Ent**)malloc(nt * sizeof(Ent*));
    memcpy(bydf, arr, nt * sizeof(Ent*));
    qsort(bydf, nt, sizeof(Ent*), cmp_df);
    printf("\nчастые термы\n");
    size_t top = nt < 15 ? nt : 15;
    for (size_t i = 0; i < top; i++) printf("%-24s %6u\n", bydf[i]->term, bydf[i]->n);
    free(bydf);
    free(arr);
    return 0;
}
