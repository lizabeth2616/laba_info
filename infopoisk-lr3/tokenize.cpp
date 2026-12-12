#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct Tok {
    std::string text;
};

static bool is_letter(char32_t c) {
    return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') ||
           (c >= U'А' && c <= U'я') || c == U'Ё' || c == U'ё';
}
static bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }
static char32_t lower_cp(char32_t c) {
    if (c >= U'A' && c <= U'Z') return c - U'A' + U'a';
    if (c >= U'А' && c <= U'Я') return c - U'А' + U'а';
    if (c == U'Ё' || c == U'ё') return U'е';
    return c;
}

static std::u32string to_u32(const std::string& s) {
    std::u32string o;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = c;
        size_t n = 1;
        if ((c & 0x80) == 0) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 31) << 6) | (static_cast<unsigned char>(s[i + 1]) & 63);
            n = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 15) << 12) |
                 ((static_cast<unsigned char>(s[i + 1]) & 63) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 63);
            n = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 7) << 18) |
                 ((static_cast<unsigned char>(s[i + 1]) & 63) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 63) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 63);
            n = 4;
        } else {
            ++i;
            continue;
        }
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
    } else if (cp < 0x10000) {
        o.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        o.push_back(static_cast<char>(0x80 | (cp & 63)));
    } else {
        o.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        o.push_back(static_cast<char>(0x80 | ((cp >> 12) & 63)));
        o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
        o.push_back(static_cast<char>(0x80 | (cp & 63)));
    }
}

static std::string to_utf8(const std::u32string& s) {
    std::string o;
    for (char32_t cp : s) append_utf8(o, cp);
    return o;
}

static std::vector<std::string> tokenize(const std::string& text) {
    auto u = to_u32(text);
    std::vector<std::string> out;
    std::u32string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        bool one_digit = cur.size() == 1 && is_digit(cur[0]);
        if (cur.size() < 2 && !one_digit) {
            cur.clear();
            return;
        }
        for (auto& c : cur) c = lower_cp(c);
        out.push_back(to_utf8(cur));
        cur.clear();
    };
    for (size_t i = 0; i < u.size(); ++i) {
        char32_t c = u[i];
        if (is_letter(c) || is_digit(c)) {
            cur.push_back(c);
            continue;
        }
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

static bool ends_with(const std::u32string& s, const std::u32string& suf) {
    if (s.size() < suf.size()) return false;
    return std::equal(suf.rbegin(), suf.rend(), s.rbegin());
}

// Суффиксный стеммер: словоформы схлопываются, но это не словарная лемма.
static std::string stem_token(const std::string& token) {
    auto u = to_u32(token);
    if (u.size() < 4) return token;
    static const char32_t* suffixes[] = {
        U"иями", U"ями", U"ами", U"ого", U"ему", U"ыми", U"ими",
        U"ешь", U"ишь", U"ете", U"ите", U"ать", U"ять", U"еть", U"ить", U"оть",
        U"вши", U"ала", U"али", U"ила", U"или", U"ыла", U"ыли", U"ела", U"ели",
        U"ает", U"яет", U"ует", U"уют", U"ают", U"яют",
        U"ов", U"ев", U"ей", U"ий", U"ый", U"ой", U"ая", U"яя", U"ое", U"ее",
        U"ые", U"ие", U"ом", U"ем", U"ам", U"ям", U"ах", U"ях", U"ую", U"юю",
        U"ал", U"ял", U"ил", U"ыл", U"ел", U"ла", U"ло", U"ли", U"ть",
        U"а", U"я", U"о", U"е", U"ы", U"и", U"у", U"ю",
    };
    if (ends_with(u, U"ся") || ends_with(u, U"сь")) {
        u.resize(u.size() - 2);
    }
    for (const char32_t* suf : suffixes) {
        std::u32string s = suf;
        size_t keep = s.size() == 1 ? 4 : 3;
        if (u.size() > s.size() && u.size() - s.size() >= keep && ends_with(u, s)) {
            u.resize(u.size() - s.size());
            break;
        }
    }
    return to_utf8(u);
}

static std::string json_unescape(const std::string& line, size_t& i) {
    std::string o;
    for (; i < line.size(); ++i) {
        char c = line[i];
        if (c == '\\' && i + 1 < line.size()) {
            char n = line[++i];
            if (n == 'n') o.push_back('\n');
            else if (n == 't') o.push_back('\t');
            else if (n == 'u' && i + 4 < line.size()) {
                int cp = 0;
                for (int k = 0; k < 4; k++) {
                    char h = line[++i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp += h - '0';
                    else if (h >= 'a' && h <= 'f') cp += h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') cp += h - 'A' + 10;
                }
                append_utf8(o, static_cast<char32_t>(cp));
            } else o.push_back(n);
            continue;
        }
        if (c == '"') break;
        o.push_back(c);
    }
    return o;
}

static std::string json_field(const std::string& line, const char* key) {
    auto pos = line.find(std::string("\"") + key + "\"");
    if (pos == std::string::npos) return "";
    pos = line.find(':', pos);
    if (pos == std::string::npos) return "";
    pos = line.find('"', pos);
    if (pos == std::string::npos) return "";
    size_t i = pos + 1;
    return json_unescape(line, i);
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

static std::string join(const std::vector<std::string>& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) o += " ";
        o += v[i];
    }
    return o;
}

struct Case {
    std::string input;
    std::vector<std::string> expect;
    std::string note;
};

static int write_token_tests(const std::string& path) {
    std::vector<Case> cases = {
        {"ЦСКА обыграл Зенит со счётом 2:1.",
         {"цска", "обыграл", "зенит", "со", "счетом", "2:1"},
         "счёт без ё, счёт матча остаётся одним токеном"},
        {"Матч прошёл в Санкт-Петербурге.",
         {"матч", "прошел", "санкт-петербурге"},
         "дефис между буквами не разрывает название, буква «в» отбрасывается"},
        {"Ёлка и ещё один гол.",
         {"елка", "еще", "один", "гол"},
         "ё приводится к е, союз «и» короче двух букв и не хранится"},
        {"Игрок №7 забил гол!",
         {"игрок", "7", "забил", "гол"},
         "номер и восклицательный знак не входят в слово"},
        {"Сезон 2024/2025, серия 3.14 и тайм 45:00.",
         {"сезон", "2024/2025", "серия", "3.14", "тайм", "45:00"},
         "числа с / . : не режутся, союз «и» отбрасывается"},
    };
    std::vector<Case> weak = {
        {"Матч в Москве и дома.",
         {"матч", "москве", "дома"},
         "союзы и предлоги из одной буквы выбрасываются: «в» и «и» пропадают"},
        {"Форвард COVID-19 пропустил тур.",
         {"covid", "19"},
         "дефис между буквой и цифрой разрывается: covid и 19 отдельно"},
        {"г. Москва, ул. Примерная",
         {"москва", "ул", "примерная"},
         "однобуквенное «г» выбрасывается, сокращение теряется"},
        {"e-mail тренера: coach@club.ru",
         {"mail", "тренера", "coach", "club", "ru"},
         "почта и латинский дефис не собираются в один токен"},
    };

    int failed = 0;
    std::ofstream out(path);
    out << u8"<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Тесты токенов</title>\n";
    out << "<style>body{margin:0;background:#121510;color:#f3ecd8;font-family:Georgia,serif}"
           "h1,h2{font-weight:normal}header,section{padding:8px 32px 20px}"
           ".card{background:#1c2418;border:1px solid #3c4932;padding:14px 16px;margin:12px 0}"
           ".ok{color:#c6e08a}.bad{color:#e7a0a0}.src{font-size:20px;margin-bottom:8px}"
           ".chip{display:inline-block;background:#2a3824;border-radius:4px;padding:3px 8px;margin:3px 4px 0 0;"
           "font-family:ui-monospace,monospace;font-size:14px}"
           "table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #343c2e;padding:6px 8px;text-align:left}"
           "</style></head><body><header><h1>Тесты токенизации</h1>"
           "<p>Правила: буква или цифра входит в токен; регистр понижается; ё становится е; "
           "дефис остаётся только между буквами; : / . - остаются только между цифрами; "
           "токен короче двух символов выбрасывается, кроме отдельной цифры.</p></header><section><h2>Проверки</h2>\n";

    for (const auto& c : cases) {
        auto got = tokenize(c.input);
        bool pass = got == c.expect;
        if (!pass) failed++;
        out << "<article class=\"card\"><div class=\"" << (pass ? "ok" : "bad") << "\">"
            << (pass ? "совпало" : "не совпало") << "</div><div class=\"src\">" << esc(c.input)
            << "</div><div>";
        for (const auto& t : got) out << "<span class=\"chip\">" << esc(t) << "</span>";
        out << "</div><p>ожидалось: " << esc(join(c.expect)) << "</p><p>" << esc(c.note) << "</p></article>\n";
        std::cout << (pass ? "OK  " : "FAIL ") << c.input << "\n    -> " << join(got) << "\n";
    }

    out << "</section><section><h2>Неудачные токены</h2>"
           "<p>Это не ошибки теста, а слабые места правил. Их нужно описать в отчёте.</p>\n";
    for (const auto& c : weak) {
        auto got = tokenize(c.input);
        out << "<article class=\"card\"><div class=\"bad\">слабое место</div><div class=\"src\">"
            << esc(c.input) << "</div><div>";
        for (const auto& t : got) out << "<span class=\"chip\">" << esc(t) << "</span>";
        out << "</div><p>" << esc(c.note) << "</p><p>как поправить: отдельное правило для буквы-цифры "
              "(COVID-19) и для адреса почты; однобуквенные сокращения хранить списком.</p></article>\n";
    }

    out << "</section><section><h2>Стемминг тех же слов</h2><table><tr><th>слово</th><th>основа</th></tr>\n";
    const char* words[] = {"выиграл", "выиграла", "выиграли", "выиграть", "зенит", "зенита", "зенитом",
                           "игрок", "игрока", "игра", "стол", "столица"};
    for (const char* w : words) {
        auto tokens = tokenize(w);
        std::string src = tokens.empty() ? w : tokens[0];
        out << "<tr><td>" << esc(src) << "</td><td>" << esc(stem_token(src)) << "</td></tr>\n";
        std::cout << "stem " << src << " -> " << stem_token(src) << "\n";
    }
    out << "</table><p>Достоинство: «выиграл / выиграла / выиграли / выиграть» сходятся в одну основу без словаря, "
           "«зенита» и «зенитом» сходятся с «зенит». "
           "Недостаток: это не лемма. «столица» становится «столиц» и не связана со «стол», "
           "а «игра» и «игрок» наоборот остаются разными, хотя человек видит один корень. "
           "Однобуквенный суффикс не отрезается, если от слова останется меньше четырёх букв, "
           "поэтому «цска» не режется. Словарная лемматизация уберёт эти ошибки, но для неё нужен морфологический словарь. "
           "В поиске основа ставится и в индекс, и в запрос: тогда «выиграла» находится по запросу «выиграл». "
           "Где станет хуже: запрос «стол» не должен находить «столицу», суффиксный метод так и не находит, "
           "а слишком общее отрезание суффикса может склеить разные слова вроде «столица» и случайного «столиц».</p></section></body></html>\n";
    std::cout << "страница тестов: " << path << "\n";
    std::cout << "провалено проверок: " << failed << "\n";
    return failed;
}

static void write_zipf(const std::string& path,
                       const std::vector<std::pair<std::string, uint64_t>>& freq,
                       uint64_t token_count) {
    std::ofstream out(path);
    out << u8"<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Закон Ципфа</title>\n";
    out << "<style>body{margin:0;background:#121510;color:#f3ecd8;font-family:Georgia,serif}"
           "header{padding:24px 32px}canvas{background:#1c2418;margin:0 32px;border:1px solid #3c4932}</style>\n";
    out << "</head><body><header><h1>Распределение терминов</h1>"
           "<p>Оси логарифмические: ранг и частота. Жёлтая линия — закон Ципфа, "
           "голубая — Мандельброт. Точки — корпус.</p>"
           "<p id=\"fit\"></p></header><canvas id=\"c\" width=\"960\" height=\"560\"></canvas><script>\n";
    out << "const ranks=[]; const freqs=[];\n";
    size_t n = freq.size();
    size_t step = std::max<size_t>(1, n / 2000);
    for (size_t i = 0; i < n; i += step) {
        out << "ranks.push(" << (i + 1) << ");freqs.push(" << freq[i].second << ");\n";
    }
    if (n && (n - 1) % step != 0) {
        out << "ranks.push(" << n << ");freqs.push(" << freq.back().second << ");\n";
    }
    uint64_t f1 = n ? freq[0].second : 1;
    uint64_t f2 = n > 1 ? freq[1].second : f1;
    double b = 0;
    if (f1 > f2) b = (2.0 * static_cast<double>(f2) - static_cast<double>(f1)) /
                     (static_cast<double>(f1) - static_cast<double>(f2));
    if (b < 0) b = 0;
    double C = static_cast<double>(f1) * (1.0 + b);
    out << "const Czipf=" << f1 << "; const Cman=" << C << "; const Bman=" << b << ";\n";
    out << "const tokens=" << token_count << "; const types=" << n << ";\n";
    out << R"JS(
const fit = document.getElementById('fit');
fit.textContent = 'Ципф: f = ' + Czipf + ' / r. Мандельброт: f = ' + Cman.toFixed(1) + ' / (r + ' + Bman.toFixed(3) + '). Токенов ' + tokens + ', разных основ ' + types + '.';
const canvas = document.getElementById('c');
const ctx = canvas.getContext('2d');
const W = canvas.width, H = canvas.height, L = 70, R = 20, T = 20, B = 50;
const maxR = ranks[ranks.length-1], maxF = freqs[0];
const lx = r => L + (Math.log(r)/Math.log(maxR)) * (W-L-R);
const ly = f => T + (1 - Math.log(f)/Math.log(maxF)) * (H-T-B);
ctx.strokeStyle = '#8d866f'; ctx.beginPath(); ctx.moveTo(L,T); ctx.lineTo(L,H-B); ctx.lineTo(W-R,H-B); ctx.stroke();
ctx.fillStyle = '#d7e37a';
for (let i=0;i<ranks.length;i++){ ctx.fillRect(lx(ranks[i]), ly(freqs[i]), 2, 2); }
ctx.strokeStyle = '#e2c14d'; ctx.beginPath();
for (let r=1;r<=maxR;r+=Math.max(1,Math.floor(maxR/400))) {
  const f = Czipf / r; if (f < 1) break;
  const x = lx(r), y = ly(f); if (r===1) ctx.moveTo(x,y); else ctx.lineTo(x,y);
}
ctx.stroke();
ctx.strokeStyle = '#8fd0e0'; ctx.beginPath();
for (let r=1;r<=maxR;r+=Math.max(1,Math.floor(maxR/400))) {
  const f = Cman / (r + Bman); if (f < 1) break;
  const x = lx(r), y = ly(f); if (r===1) ctx.moveTo(x,y); else ctx.lineTo(x,y);
}
ctx.stroke();
ctx.fillStyle = '#b7ad96'; ctx.font = '14px Georgia';
ctx.fillText('ранг', W/2, H-12); ctx.fillText('частота', 8, 18);
)JS";
    out << "</script></body></html>\n";
}

int main(int argc, char** argv) {
    int failed = write_token_tests("tokens_test.html");
    std::string corpus;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--test") continue;
        corpus = a;
    }
    if (corpus.empty()) {
        std::cout << "корпус не передан, посчитаны только тесты.\n";
        std::cout << "полный прогон: ./tokenize corpus.jsonl\n";
        return failed ? 1 : 0;
    }

    std::ifstream in(corpus);
    if (!in) {
        std::cerr << "не открыть " << corpus << "\n";
        return 1;
    }

    std::unordered_map<std::string, uint64_t> stems;
    uint64_t tokens = 0, chars = 0, bytes = 0, docs = 0;
    std::vector<std::pair<uint64_t, double>> checkpoints;
    auto t0 = std::chrono::steady_clock::now();
    std::string line;
    while (std::getline(in, line)) {
        std::string text = json_field(line, "text");
        if (text.empty()) text = line;
        bytes += text.size();
        auto parts = tokenize(text);
        for (const auto& p : parts) {
            tokens++;
            chars += to_u32(p).size();
            stems[stem_token(p)]++;
        }
        docs++;
        if (docs == 5000 || docs == 10000 || docs == 20000 || docs % 50000 == 0) {
            double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            checkpoints.push_back({docs, sec});
            std::cout << "документов " << docs << ", сек " << sec << "\n";
        }
    }
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::vector<std::pair<std::string, uint64_t>> freq(stems.begin(), stems.end());
    std::sort(freq.begin(), freq.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    write_zipf("zipf.html", freq, tokens);

    std::ofstream stats("tokenize_stats.txt");
    auto dump = [&](std::ostream& o) {
        o << "документов: " << docs << "\n";
        o << "токенов: " << tokens << "\n";
        o << "средняя длина токена, символов: " << (tokens ? double(chars) / tokens : 0) << "\n";
        o << "разных основ после стемминга: " << stems.size() << "\n";
        o << "байт текста: " << bytes << "\n";
        o << "время, с: " << sec << "\n";
        o << "КБ/с: " << (sec ? (bytes / 1024.0) / sec : 0) << "\n";
        o << "зависимость времени от объёма:\n";
        for (auto [n, t] : checkpoints) o << "  " << n << " документов — " << t << " с\n";
        o << "самые частые основы:\n";
        for (size_t i = 0; i < std::min<size_t>(20, freq.size()); ++i)
            o << "  " << freq[i].first << "\t" << freq[i].second << "\n";
    };
    dump(stats);
    dump(std::cout);
    std::cout << "график: zipf.html\n";
    return failed ? 1 : 0;
}
