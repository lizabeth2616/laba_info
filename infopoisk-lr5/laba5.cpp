// Сборка и запуск:
//   c++ -std=c++17 -O2 -o laba5 laba5.cpp
//   ./laba5 corpus.jsonl
// Страница для защиты: laba5.html
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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

// Для Ципфа однобуквенные слова не выбрасываются: в русском это «и» и «в».
static std::vector<std::string> tokenize(const std::string& text) {
    auto u = to_u32(text);
    std::vector<std::string> out;
    std::u32string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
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

struct Fit { double C, s, b, err; };

static Fit fit_zipf(const std::vector<uint64_t>& freq, const std::vector<size_t>& used) {
    double acc = 0;
    for (size_t i : used) acc += std::log(static_cast<double>(freq[i])) + std::log(static_cast<double>(i + 1));
    Fit f{std::exp(acc / static_cast<double>(used.size())), 1.0, 0.0, 0};
    double err = 0;
    for (size_t i : used) {
        double pred = f.C / static_cast<double>(i + 1);
        double d = std::log(static_cast<double>(freq[i])) - std::log(pred);
        err += d * d;
    }
    f.err = err / static_cast<double>(used.size());
    return f;
}

static Fit fit_mandelbrot(const std::vector<uint64_t>& freq, const std::vector<size_t>& used) {
    Fit best{0, 1, 0, 1e300};
    for (int step = 0; step <= 80; ++step) {
        double b = step * 0.5;
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        double n = static_cast<double>(used.size());
        for (size_t i : used) {
            double x = std::log(static_cast<double>(i + 1) + b);
            double y = std::log(static_cast<double>(freq[i]));
            sx += x; sy += y; sxx += x * x; sxy += x * y;
        }
        double den = n * sxx - sx * sx;
        if (std::fabs(den) < 1e-12) continue;
        double slope = (n * sxy - sx * sy) / den;
        double intercept = (sy - slope * sx) / n;
        double s = -slope;
        if (s < 0.3 || s > 2.5) continue;
        double C = std::exp(intercept);
        double err = 0;
        for (size_t i : used) {
            double pred = C / std::pow(static_cast<double>(i + 1) + b, s);
            double d = std::log(static_cast<double>(freq[i])) - std::log(pred);
            err += d * d;
        }
        err /= n;
        if (err < best.err) best = {C, s, b, err};
    }
    return best;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "запуск: ./laba5 corpus.jsonl\n";
        return 2;
    }
    std::ifstream in(argv[1]);
    if (!in) {
        std::cerr << "не открыть " << argv[1] << "\n";
        return 1;
    }
    std::unordered_map<std::string, uint64_t> counts;
    uint64_t tokens = 0, docs = 0;
    std::string line;
    while (std::getline(in, line)) {
        std::string text = json_field(line, "text");
        if (text.empty()) text = line;
        for (const auto& t : tokenize(text)) counts[t]++;
        docs++;
        if (docs % 10000 == 0) std::cout << "документов " << docs << "\n";
    }
    tokens = 0;
    for (const auto& kv : counts) tokens += kv.second;
    if (counts.empty()) {
        std::cerr << "в корпусе нет терминов\n";
        return 1;
    }
    std::vector<std::pair<std::string, uint64_t>> items(counts.begin(), counts.end());
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    std::vector<uint64_t> freq(items.size());
    for (size_t i = 0; i < items.size(); ++i) freq[i] = items[i].second;

    std::vector<size_t> used;
    for (size_t i = 0; i < freq.size(); ++i)
        if (freq[i] >= 3) used.push_back(i);
    if (used.size() < 5) used.clear();
    if (used.empty())
        for (size_t i = 0; i < freq.size(); ++i) used.push_back(i);

    Fit zipf = fit_zipf(freq, used);
    Fit mand = fit_mandelbrot(freq, used);

    uint64_t hapax = 0;
    for (auto f : freq) if (f == 1) hapax++;

    size_t worst = 0;
    double worst_gap = -1;
    for (size_t i : used) {
        double pred = zipf.C / static_cast<double>(i + 1);
        double gap = std::fabs(std::log(static_cast<double>(freq[i])) - std::log(pred));
        if (gap > worst_gap) { worst_gap = gap; worst = i; }
    }

    std::ofstream txt("laba5.txt");
    auto dump = [&](std::ostream& o) {
        o << "документов: " << docs << "\n";
        o << "токенов: " << tokens << "\n";
        o << "разных терминов: " << items.size() << "\n";
        o << "терминов с частотой 1: " << hapax
          << " (" << (100.0 * hapax / items.size()) << "%)\n";
        o << "Ципф: f = " << zipf.C << " / r\n";
        o << "ошибка Ципфа, средний квадрат логарифма: " << zipf.err << "\n";
        o << "Мандельброт: f = " << mand.C << " / (r + " << mand.b << ")^" << mand.s << "\n";
        o << "константы Мандельброта: C = " << mand.C << ", b = " << mand.b << ", s = " << mand.s << "\n";
        o << "ошибка Мандельброта, средний квадрат логарифма: " << mand.err << "\n";
        o << "подбор по терминам с частотой не ниже 3\n";
        o << "самое большое расхождение с Ципфом: ранг " << (worst + 1)
          << ", термин «" << items[worst].first << "», частота " << items[worst].second << "\n";
        o << "частые термины:\n";
        for (size_t i = 0; i < std::min<size_t>(15, items.size()); ++i)
            o << "  " << (i + 1) << "\t" << items[i].first << "\t" << items[i].second << "\n";
    };
    dump(txt);
    dump(std::cout);

    std::ofstream html("laba5.html");
    html << "<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Лаба 5. Закон Ципфа</title><style>"
            "body{margin:0;background:#121510;color:#f3ecd8;font-family:Georgia,serif}"
            "header,section{padding:8px 32px 18px}h1,h2{font-weight:normal}"
            "canvas{background:#1c2418;border:1px solid #3c4932}"
            "table{border-collapse:collapse}td,th{border-bottom:1px solid #343c2e;padding:4px 10px;text-align:left}"
            ".sw{display:inline-block;width:12px;height:12px;margin-right:6px}"
            "</style></head><body><header><h1>Лаба 5. Закон Ципфа</h1>"
            "<p>Оси логарифмические: по горизонтали ранг термина, по вертикали частота. "
            "Точки — корпус. Жёлтая линия — закон Ципфа f = C / r. "
            "Голубая — закон Мандельброта f = C / (r + b)<sup>s</sup>.</p>"
            "<p>Ципф: C = " << zipf.C << ". "
            "Мандельброт: C = " << mand.C << ", b = " << mand.b << ", s = " << mand.s << ". "
            "Средний квадрат отклонения логарифма: Ципф " << zipf.err
            << ", Мандельброт " << mand.err << ".</p></header>"
            "<section><canvas id=\"c\" width=\"960\" height=\"560\"></canvas>"
            "<p><span class=\"sw\" style=\"background:#d7e37a\"></span>корпус "
            "<span class=\"sw\" style=\"background:#e2c14d\"></span>Ципф "
            "<span class=\"sw\" style=\"background:#8fd0e0\"></span>Мандельброт</p></section>\n";
    html << "<script>\nconst ranks=[]; const freqs=[];\n";
    for (size_t i = 0; i < items.size();) {
        html << "ranks.push(" << (i + 1) << ");freqs.push(" << freq[i] << ");\n";
        if (i < 80) i++;
        else i += std::max<size_t>(1, i / 40);
    }
    if (!items.empty() && items.size() > 1) {
        html << "ranks.push(" << items.size() << ");freqs.push(" << freq.back() << ");\n";
    }
    html << "const Cz=" << zipf.C << ", Cm=" << mand.C << ", Bm=" << mand.b << ", Sm=" << mand.s << ";\n";
    html << R"JS(
const canvas = document.getElementById('c');
const ctx = canvas.getContext('2d');
const W = canvas.width, H = canvas.height, L = 70, R = 24, T = 20, B = 48;
const maxR = Math.max(2, ranks[ranks.length - 1]);
const maxF = Math.max(freqs[0], Cz);
const lx = r => L + (Math.log(r) / Math.log(maxR)) * (W - L - R);
const ly = f => T + (1 - Math.log(Math.max(f, 1)) / Math.log(maxF)) * (H - T - B);
ctx.strokeStyle = '#8d866f';
ctx.beginPath(); ctx.moveTo(L, T); ctx.lineTo(L, H - B); ctx.lineTo(W - R, H - B); ctx.stroke();
ctx.fillStyle = '#d7e37a';
for (let i = 0; i < ranks.length; i++) ctx.fillRect(lx(ranks[i]), ly(freqs[i]), 2.2, 2.2);
function line(color, fn) {
  ctx.strokeStyle = color; ctx.beginPath();
  let moved = false;
  const step = Math.max(1, Math.floor(maxR / 400));
  for (let r = 1; r <= maxR; r += step) {
    const f = fn(r);
    if (f < 0.8) break;
    const x = lx(r), y = ly(f);
    if (!moved) { ctx.moveTo(x, y); moved = true; } else ctx.lineTo(x, y);
  }
  ctx.stroke();
}
line('#e2c14d', r => Cz / r);
line('#8fd0e0', r => Cm / Math.pow(r + Bm, Sm));
ctx.fillStyle = '#b7ad96'; ctx.font = '14px Georgia';
ctx.fillText('ранг', W / 2, H - 12);
ctx.fillText('частота', 8, 16);
)JS";
    html << "</script><section><h2>Частые термины</h2><table><tr><th>ранг</th><th>термин</th><th>частота</th><th>Ципф</th><th>Мандельброт</th></tr>\n";
    for (size_t i = 0; i < std::min<size_t>(15, items.size()); ++i) {
        double rz = zipf.C / static_cast<double>(i + 1);
        double rm = mand.C / std::pow(static_cast<double>(i + 1) + mand.b, mand.s);
        html << "<tr><td>" << (i + 1) << "</td><td>" << esc(items[i].first) << "</td><td>" << items[i].second
             << "</td><td>" << static_cast<uint64_t>(rz) << "</td><td>" << static_cast<uint64_t>(rm) << "</td></tr>\n";
    }
    html << "</table></section><section><h2>Почему график расходится с прямой Ципфа</h2>"
            "<p>Закон Ципфа на логарифмических осях — прямая с наклоном −1: частота обратно пропорциональна рангу. "
            "У корпуса наклон другой, поэтому жёлтая линия совпадает с точками только на среднем участке.</p>"
            "<p>В голове списка стоят служебные слова. Их частота определяется грамматикой языка, а не темой спорта, "
            "и константа C, подобранная по всему диапазону, не обязана попасть в самое частое слово. "
            "Самое большое отклонение от жёлтой линии в зоне подбора — ранг "
         << (worst + 1) << ", термин «" << esc(items[worst].first) << "», частота " << items[worst].second << ".</p>"
            "<p>В хвосте " << hapax << " терминов из " << items.size()
         << " встретились один раз. Это фамилии, счета и редкие названия. На графике они образуют горизонтальную полку: "
            "частота уже не падает, а ранг ещё растёт. Прямая Ципфа полку не описывает, потому что закон сформулирован для очень длинного текста, "
            "а здесь документов " << docs << ".</p>"
            "<p>Середина тоже не идеальна: в спортивных статьях одни и те же клубы и игроки повторяются пачками, "
            "поэтому на гладком спаде появляются ступеньки одинаковой частоты.</p>"
            "<p>Закон Мандельброта добавляет сдвиг b и свободный показатель s. "
            "Сдвиг не даёт формуле завышать частоту первого ранга, показатель повторяет реальный наклон. "
            "Подобранные константы: C = " << mand.C << ", b = " << mand.b << ", s = " << mand.s
         << ". Средний квадрат логарифмической ошибки у него " << mand.err
         << ", у Ципфа " << zipf.err << ". Поэтому голубая линия ближе к точкам, но хвост из единичных частот не убирает и она.</p>"
            "</section></body></html>\n";
    std::cout << "график: laba5.html\nчисла: laba5.txt\n";
    return 0;
}
