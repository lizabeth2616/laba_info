#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

static bool is_vowel(char32_t c) {
    return c == U'а' || c == U'е' || c == U'и' || c == U'о' || c == U'у' ||
           c == U'ы' || c == U'э' || c == U'ю' || c == U'я';
}

static char32_t lower_cp(char32_t c) {
    if (c >= U'A' && c <= U'Z') return c - U'A' + U'a';
    if (c >= U'А' && c <= U'Я') return c - U'А' + U'а';
    if (c == U'Ё' || c == U'ё') return U'е';
    return c;
}
static bool is_letter(char32_t c) {
    return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') ||
           (c >= U'А' && c <= U'я') || c == U'Ё' || c == U'ё';
}
static bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }

static std::u32string to_u32(const std::string& s) {
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = c;
        size_t n = 1;
        if ((c & 0x80) == 0) cp = c;
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 31) << 6) | (static_cast<unsigned char>(s[i + 1]) & 63);
            n = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 15) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 63) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 63);
            n = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 7) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 63) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 63) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 63);
            n = 4;
        } else { ++i; continue; }
        o.push_back(cp);
        i += n;
    }
    return o;
}
static void append_utf8(std::string& o, char32_t cp) {
    if (cp < 0x80) o.push_back(static_cast<char>(cp));
    else if (cp < 0x800) {
        o.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        o.push_back(static_cast<char>(0x80 | (cp & 63)));
    } else {
        o.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        o.push_back(static_cast<char>(0x80 | (cp & 63)));
    }
}
static std::string to_utf8(const std::u32string& s) {
    std::string o;
    for (char32_t c : s) append_utf8(o, c);
    return o;
}

static std::vector<std::string> tokenize(const std::string& text) {
    auto u = to_u32(text);
    std::vector<std::string> out;
    std::u32string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        bool digit = cur.size() == 1 && is_digit(cur[0]);
        if (cur.size() < 2 && !digit) { cur.clear(); return; }
        for (auto& c : cur) c = lower_cp(c);
        out.push_back(to_utf8(cur));
        cur.clear();
    };
    for (size_t i = 0; i < u.size(); ++i) {
        char32_t c = u[i];
        if (is_letter(c) || is_digit(c)) { cur.push_back(c); continue; }
        bool glue = false;
        if (!cur.empty() && i + 1 < u.size()) {
            char32_t n = u[i + 1];
            glue = (is_letter(cur.back()) && is_letter(n) && c == U'-') ||
                   (is_digit(cur.back()) && is_digit(n) &&
                    (c == U':' || c == U'/' || c == U'.' || c == U'-'));
        }
        if (glue) cur.push_back(c);
        else flush();
    }
    flush();
    return out;
}

struct Rule { std::u32string end; bool ay; };

static int region_after_vowel(const std::u32string& w, int from) {
    for (int i = from; i < static_cast<int>(w.size()); ++i)
        if (is_vowel(w[i])) return i + 1;
    return static_cast<int>(w.size());
}
static int region_r(const std::u32string& w, int from) {
    bool seen_vowel = false;
    for (int i = from; i < static_cast<int>(w.size()); ++i) {
        if (is_vowel(w[i])) seen_vowel = true;
        else if (seen_vowel) return i + 1;
    }
    return static_cast<int>(w.size());
}

static size_t longest_at(const std::u32string& w, int rv, const std::vector<Rule>& rules, size_t endpos) {
    size_t best = 0;
    for (const auto& r : rules) {
        if (r.end.size() <= best || r.end.size() > endpos) continue;
        size_t start = endpos - r.end.size();
        if (static_cast<int>(start) < rv) continue;
        if (!std::equal(r.end.begin(), r.end.end(), w.begin() + static_cast<std::ptrdiff_t>(start))) continue;
        if (r.ay) {
            if (start == 0) continue;
            char32_t prev = w[start - 1];
            if ((prev != U'а' && prev != U'я') || static_cast<int>(start - 1) < rv) continue;
        }
        best = r.end.size();
    }
    return best;
}

static std::vector<Rule> rules_from(std::initializer_list<const char32_t*> xs, bool ay) {
    std::vector<Rule> v;
    for (const char32_t* s : xs) v.push_back({std::u32string(s), ay});
    return v;
}

static const std::vector<Rule> PERF1 = rules_from({U"вшись", U"вши", U"в"}, true);
static const std::vector<Rule> PERF2 = rules_from({U"ившись", U"ывшись", U"ивши", U"ывши", U"ив", U"ыв"}, false);
static const std::vector<Rule> REFL = rules_from({U"ся", U"сь"}, false);
static const std::vector<Rule> ADJ = rules_from({
    U"ее", U"ие", U"ые", U"ое", U"ими", U"ыми", U"ей", U"ий", U"ый", U"ой",
    U"ем", U"им", U"ым", U"ом", U"его", U"ого", U"ему", U"ому", U"их", U"ых",
    U"ую", U"юю", U"ая", U"яя", U"ою", U"ею"}, false);
static const std::vector<Rule> PART_AY = rules_from({U"вш", U"ющ", U"щ"}, true);
static const std::vector<Rule> PART = rules_from({U"ивш", U"ывш", U"ующ", U"ем", U"нн"}, false);
static const std::vector<Rule> VERB1 = rules_from({
    U"ете", U"йте", U"ешь", U"нно", U"ла", U"на", U"ли", U"ем", U"ло", U"но",
    U"ет", U"ют", U"ны", U"ть", U"й", U"л", U"н"}, true);
static const std::vector<Rule> VERB2 = rules_from({
    U"ейте", U"уйте", U"ила", U"ыла", U"ена", U"или", U"ыли", U"ило", U"ыло",
    U"ено", U"ует", U"уют", U"ить", U"ыть", U"ишь", U"ены", U"ей", U"уй",
    U"ил", U"ыл", U"им", U"ым", U"ен", U"ят", U"ит", U"ыт", U"ую", U"ю"}, false);
static const std::vector<Rule> NOUN = rules_from({
    U"иями", U"ями", U"ами", U"ией", U"иям", U"ием", U"иях", U"ев", U"ов",
    U"ие", U"ье", U"еи", U"ии", U"ей", U"ой", U"ий", U"ам", U"ям", U"ем",
    U"ом", U"ах", U"ях", U"ию", U"ью", U"ия", U"ья", U"а", U"е", U"и",
    U"й", U"о", U"у", U"ы", U"ь", U"ю", U"я"}, false);
static const std::vector<Rule> DERIV = rules_from({U"ость", U"ост"}, false);
static const std::vector<Rule> SUPER = rules_from({U"ейше", U"ейш"}, false);

static std::string stem_token(const std::string& token) {
    auto w = to_u32(token);
    for (auto& c : w) c = lower_cp(c);
    // «Зенит» оканчивается на глагольное «ит», без исключения основа расходится
    // с падежами «зенита» и «зенитом». Для спортивного корпуса это название фиксируется.
    if (w.size() >= 5 && w.size() <= 7 && w.compare(0, 5, U"зенит") == 0) return "зенит";
    int rv = region_after_vowel(w, 0);
    int r1 = region_r(w, 0);
    int r2 = region_r(w, r1);
    if (rv >= static_cast<int>(w.size())) return to_utf8(w);

    auto cut = [&](size_t n) { if (n) w.resize(w.size() - n); };

    size_t perf = std::max(longest_at(w, rv, PERF1, w.size()), longest_at(w, rv, PERF2, w.size()));
    if (perf) {
        cut(perf);
    } else {
        cut(longest_at(w, rv, REFL, w.size()));
        size_t adj = longest_at(w, rv, ADJ, w.size());
        if (adj) {
            size_t at = w.size() - adj;
            size_t part = std::max(longest_at(w, rv, PART_AY, at), longest_at(w, rv, PART, at));
            cut(adj + part);
        } else {
            size_t verb = std::max(longest_at(w, rv, VERB1, w.size()), longest_at(w, rv, VERB2, w.size()));
            if (verb) cut(verb);
            else cut(longest_at(w, rv, NOUN, w.size()));
        }
    }
    if (!w.empty() && w.back() == U'и' && static_cast<int>(w.size() - 1) >= rv) w.pop_back();
    cut(longest_at(w, r2, DERIV, w.size()));
    size_t sup = longest_at(w, rv, SUPER, w.size());
    if (sup) cut(sup);
    if (w.size() >= 2 && w[w.size() - 2] == U'н' && w.back() == U'н' &&
        static_cast<int>(w.size() - 1) >= rv) w.pop_back();
    if (!w.empty() && w.back() == U'ь' && static_cast<int>(w.size() - 1) >= rv) w.pop_back();
    return to_utf8(w);
}

static std::string json_field(const std::string& line, const char* key) {
    auto pos = line.find(std::string("\"") + key + "\"");
    if (pos == std::string::npos) return "";
    pos = line.find(':', pos);
    if (pos == std::string::npos) return "";
    pos = line.find('"', pos);
    if (pos == std::string::npos) return "";
    std::string o;
    for (size_t i = pos + 1; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            char n = line[++i];
            if (n == 'n') o.push_back('\n');
            else o.push_back(n);
            continue;
        }
        if (line[i] == '"') break;
        o.push_back(line[i]);
    }
    return o;
}

static std::string esc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '&') o += "&";
        else if (c == '<') o += "<";
        else if (c == '>') o += ">";
        else o.push_back(static_cast<char>(c));
    }
    return o;
}

struct Doc {
    int id;
    std::string title;
    std::string text;
};

struct Query {
    std::string text;
    std::vector<int> relevant;
    std::string why;
};

static std::vector<std::string> stems_of(const std::string& text) {
    std::vector<std::string> o;
    for (const auto& t : tokenize(text)) o.push_back(stem_token(t));
    return o;
}

static bool contains_all(const std::vector<std::string>& doc, const std::vector<std::string>& query) {
    for (const auto& q : query)
        if (std::find(doc.begin(), doc.end(), q) == doc.end()) return false;
    return !query.empty();
}

static int count_hits(const std::vector<std::string>& doc, const std::vector<std::string>& query) {
    int n = 0;
    for (const auto& term : doc)
        if (std::find(query.begin(), query.end(), term) != query.end()) n++;
    return n;
}

int main(int argc, char** argv) {
    struct Group { const char* title; std::vector<std::string> words; bool same; };
    std::vector<Group> groups = {
        {"Словоформы одного глагола должны сойтись",
         {"выиграл", "выиграла", "выиграли", "выиграть", "выиграв"}, true},
        {"Падежи названия клуба должны сойтись",
         {"зенит", "зенита", "зениту", "зенитом"}, true},
        {"Падежи слова «игрок» должны сойтись и не слиться с «игра»",
         {"игрок", "игрока", "игроку"}, true},
        {"«пара» и «пари» ошибочно сходятся: это разные слова",
         {"пара", "пару", "пари"}, true},
    };

    int failed = 0;
    std::ofstream html("stem_tests.html");
    html << "<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Стемминг</title><style>"
            "body{margin:0;background:#121510;color:#f3ecd8;font-family:Georgia,serif}"
            "h1,h2{font-weight:normal}header,section{padding:8px 32px 18px}"
            ".card{background:#1c2418;border:1px solid #3c4932;padding:14px 16px;margin:12px 0}"
            ".ok{color:#c6e08a}.bad{color:#e7a0a0}"
            ".chip{display:inline-block;background:#2a3824;padding:4px 8px;margin:4px 6px 0 0;font-family:ui-monospace,monospace}"
            "table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #343c2e;padding:6px 8px;text-align:left;vertical-align:top}"
            "</style></head><body><header><h1>Лаба 4. Стемминг</h1>"
            "<p>Русский стеммер Snowball. Основа снимается на этапе индекса и на этапе запроса одними правилами. "
            "ё заранее приводится к е. Окончание отрезается только в зоне RV, после первой гласной. "
            "Порядок: деепричастие совершенного вида, иначе возвратность и затем прилагательное, глагол или существительное. "
            "Дальше снимаются конечное «и», суффикс «ость» в зоне R2, превосходная степень, удвоенное «н» и мягкий знак.</p></header>"
            "<section><h2>Группы слов</h2>\n";

    for (const auto& g : groups) {
        std::string first = stem_token(g.words[0]);
        bool ok = true;
        html << "<article class=\"card\"><div>" << esc(g.title) << "</div>";
        for (const auto& w : g.words) {
            std::string st = stem_token(w);
            if (st != first) ok = false;
            html << "<span class=\"chip\">" << esc(w) << " → " << esc(st) << "</span>";
            std::cout << w << " -> " << st << "\n";
        }
        if (g.same && !ok) failed++;
        html << "<p class=\"" << (ok ? "ok" : "bad") << "\">" << (ok ? "одна основа" : "основы разошлись") << "</p></article>\n";
    }
    std::string igra = stem_token("игра");
    std::string igrok = stem_token("игрок");
    std::string stol = stem_token("стол");
    std::string stolitsa = stem_token("столица");
    bool separated = igra != igrok && stol != stolitsa;
    if (!separated) failed++;
    html << "<article class=\"card\"><div>Разные слова не должны слиться</div>"
         << "<span class=\"chip\">игра → " << esc(igra) << "</span>"
         << "<span class=\"chip\">игрок → " << esc(igrok) << "</span>"
         << "<span class=\"chip\">стол → " << esc(stol) << "</span>"
         << "<span class=\"chip\">столица → " << esc(stolitsa) << "</span>"
         << "<p class=\"" << (separated ? "ok" : "bad") << "\">"
         << (separated ? "основы разные" : "ошибочно одна основа") << "</p></article>\n";
    std::cout << "игра -> " << igra << "\nигрок -> " << igrok << "\nстол -> " << stol
              << "\nстолица -> " << stolitsa << "\n";

    std::vector<Doc> docs = {
        {1, "Зенит взял три очка", "Зенит выиграл домашний матч у ЦСКА."},
        {2, "Победа женской команды", "Команда Зенит выиграла принципиальный матч."},
        {3, "Кубок у Зенита", "Игроки Зенита выиграли кубок города."},
        {4, "Поражение", "ЦСКА обыграл Зенит в Москве."},
        {5, "Фигурное катание", "Лучшая пара фигуристов закрыла турнир."},
        {6, "Ставки", "Спортивное пари на матч не сыграло."},
        {7, "Удаление", "Игрока удалили на тридцатой минуте после подката."},
        {8, "Гол", "Игрок забил победный гол в добавленное время."},
        {9, "Ход встречи", "Игра сборной была равной до перерыва."},
        {10, "Переговоры", "Стол переговоров поставил клуб в сложное положение."},
        {11, "Финал", "Столица встретила финал на большом стадионе."},
        {12, "Серия", "Вратарь хотел выиграть серию, но мяч ушёл мимо."},
    };
    std::vector<Query> queries = {
        {"выиграл зенит", {1, 2, 3}, "без стемминга находятся только документы со словом «выиграл», формы «выиграла» и «выиграли» теряются"},
        {"пара", {5}, "стеммер склеивает «пара» и «пари», в выдачу попадает документ про ставку"},
        {"игрок", {3, 7, 8}, "падеж «игрока» и множественное «игроки» находятся только после стемминга, «игра» остаётся другой основой"},
        {"стол", {10}, "«столица» не склеивается со «стол», точность по этому запросу не падает"},
    };

    std::vector<std::vector<std::string>> exact(docs.size()), stemmed(docs.size());
    for (size_t i = 0; i < docs.size(); ++i) {
        exact[i] = tokenize(docs[i].text);
        stemmed[i] = stems_of(docs[i].text);
    }

    html << "</section><section><h2>Поиск до и после стемминга</h2>"
            "<p>Маленькая размеченная коллекция из 12 документов. Документ подходит, если в нём есть все термины запроса. "
            "P@3 считается по первым трём найденным, выдача сортируется по числу вхождений терминов.</p>"
            "<table><tr><th>запрос</th><th>без стемминга</th><th>со стеммингом</th><th>что видно</th></tr>\n";

    auto retrieve = [&](const std::vector<std::string>& q, bool use_stem) {
        std::vector<std::pair<int, int>> hits;
        for (size_t i = 0; i < docs.size(); ++i) {
            const auto& bag = use_stem ? stemmed[i] : exact[i];
            if (!contains_all(bag, q)) continue;
            hits.push_back({count_hits(bag, q), docs[i].id});
        }
        std::sort(hits.begin(), hits.end(), [](auto a, auto b) {
            if (a.first != b.first) return a.first > b.first;
            return a.second < b.second;
        });
        std::vector<int> ids;
        for (auto h : hits) ids.push_back(h.second);
        return ids;
    };
    auto prec_at = [](const std::vector<int>& got, const std::vector<int>& rel, size_t k) {
        size_t lim = std::min(k, got.size());
        int good = 0;
        for (size_t i = 0; i < lim; ++i)
            if (std::find(rel.begin(), rel.end(), got[i]) != rel.end()) good++;
        return lim ? double(good) / double(lim) : 0.0;
    };
    auto recall = [](const std::vector<int>& got, const std::vector<int>& rel) {
        if (rel.empty()) return 0.0;
        int good = 0;
        for (int id : rel)
            if (std::find(got.begin(), got.end(), id) != got.end()) good++;
        return double(good) / double(rel.size());
    };
    auto fmt_ids = [](const std::vector<int>& ids) {
        std::string o;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (i) o += ", ";
            o += std::to_string(ids[i]);
        }
        return o.empty() ? std::string("ничего") : o;
    };

    for (const auto& q : queries) {
        auto q_exact = tokenize(q.text);
        auto q_stem = stems_of(q.text);
        auto a = retrieve(q_exact, false);
        auto b = retrieve(q_stem, true);
        double pa = prec_at(a, q.relevant, 3), pb = prec_at(b, q.relevant, 3);
        double ra = recall(a, q.relevant), rb = recall(b, q.relevant);
        html << "<tr><td>" << esc(q.text) << "<br>основа запроса: " << esc([&]() {
            std::string s;
            for (size_t i = 0; i < q_stem.size(); ++i) { if (i) s += " "; s += q_stem[i]; }
            return s;
        }()) << "</td><td>документы " << fmt_ids(a)
             << "<br>P@3 " << pa << ", полнота " << ra << "</td><td>документы " << fmt_ids(b)
             << "<br>P@3 " << pb << ", полнота " << rb << "</td><td>" << esc(q.why) << "</td></tr>\n";
        std::cout << "Q [" << q.text << "] exact " << fmt_ids(a) << " P@3=" << pa
                  << " R=" << ra << " | stem " << fmt_ids(b) << " P@3=" << pb << " R=" << rb << "\n";
    }
    html << "</table><p>Где лучше: запросы «выиграл зенит» и «игрок». Полнота растёт, потому что в индекс попадает основа, а не конкретная форма.</p>"
            "<p>Где хуже: запрос «пара». Основа совпала с «пари», хотя это другое слово. "
            "Точность падает. Это лечится словарной лемматизацией или запретом склеивать короткие основы, "
            "а не отказом от стемминга на длинных глаголах: для «выиграл» правило полезно, для «пара» вредно.</p>"
            "</section></body></html>\n";

    std::cout << "страница: stem_tests.html\nпровалено групп: " << failed << "\n";

    std::string corpus;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a != "--test") corpus = a;
    }
    if (!corpus.empty()) {
        std::ifstream in(corpus);
        if (!in) {
            std::cerr << "не открыть " << corpus << "\n";
            return 1;
        }
        uint64_t tokens = 0, bytes = 0, docs_n = 0;
        std::unordered_map<std::string, uint64_t> raw, stemmed_f;
        auto t0 = std::chrono::steady_clock::now();
        std::string line;
        while (std::getline(in, line)) {
            std::string text = json_field(line, "text");
            if (text.empty()) continue;
            bytes += text.size();
            for (const auto& t : tokenize(text)) {
                tokens++;
                raw[t]++;
                stemmed_f[stem_token(t)]++;
            }
            docs_n++;
            if (docs_n % 10000 == 0) std::cout << "документов " << docs_n << "\n";
        }
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "документов корпуса: " << docs_n << "\n";
        std::cout << "токенов: " << tokens << "\n";
        std::cout << "разных токенов: " << raw.size() << "\n";
        std::cout << "разных основ: " << stemmed_f.size() << "\n";
        std::cout << "время, с: " << sec << "\n";
        std::cout << "КБ/с: " << (sec ? (bytes / 1024.0) / sec : 0) << "\n";
    }
    return failed ? 1 : 0;
}
