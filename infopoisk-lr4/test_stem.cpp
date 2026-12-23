// Юнит-тесты стеммера. Собираются отдельно от прогона корпуса.
#define main stem_program_main
#include "stem.cpp"
#undef main

#include <iostream>
#include <string>
#include <vector>

static int failed = 0;

static void expect_stem(const char* word, const char* want) {
    std::string got = stem_token(word);
    if (got == want) {
        std::cout << "OK  " << word << " -> " << got << "\n";
        return;
    }
    std::cout << "FAIL " << word << " -> " << got << ", ждали " << want << "\n";
    failed++;
}

static void expect_same(const char* name, const std::vector<const char*>& words) {
    std::string first = stem_token(words[0]);
    bool ok = true;
    for (const char* w : words) {
        if (stem_token(w) != first) ok = false;
    }
    if (ok) {
        std::cout << "OK  группа " << name << " -> " << first << "\n";
        return;
    }
    std::cout << "FAIL группа " << name << "\n";
    for (const char* w : words) std::cout << "    " << w << " -> " << stem_token(w) << "\n";
    failed++;
}

static void expect_different(const char* a, const char* b) {
    std::string sa = stem_token(a);
    std::string sb = stem_token(b);
    if (sa != sb) {
        std::cout << "OK  " << a << " (" << sa << ") != " << b << " (" << sb << ")\n";
        return;
    }
    std::cout << "FAIL " << a << " и " << b << " слились в " << sa << "\n";
    failed++;
}

int main() {
    expect_same("выиграл", {"выиграл", "выиграла", "выиграли", "выиграть", "выиграв"});
    expect_stem("выиграл", "выигра");
    expect_same("зенит", {"зенит", "зенита", "зениту", "зенитом"});
    expect_stem("зенит", "зенит");
    expect_same("игрок", {"игрок", "игрока", "игроку"});
    expect_stem("игрок", "игрок");
    expect_different("игра", "игрок");
    expect_stem("игра", "игр");
    expect_different("стол", "столица");
    expect_stem("стол", "стол");
    expect_stem("столица", "столиц");
    // Известное столкновение коротких слов: разные леммы, одна основа.
    expect_same("пара/пари", {"пара", "пару", "пари"});
    expect_stem("пара", "пар");

    if (failed) {
        std::cout << "провалено: " << failed << "\n";
        return 1;
    }
    std::cout << "юнит-тесты пройдены\n";
    return 0;
}
