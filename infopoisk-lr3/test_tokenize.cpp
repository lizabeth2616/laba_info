// Юнит-тесты токенизатора. Собираются отдельно от прогона корпуса.
#define main tokenize_program_main
#include "tokenize.cpp"
#undef main

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

static int failed = 0;

static void expect_tokens(const char* name, const std::string& text, const std::vector<std::string>& want) {
    auto got = tokenize(text);
    if (got == want) {
        std::cout << "OK  " << name << "\n";
        return;
    }
    std::cout << "FAIL " << name << "\n    получили: " << join(got) << "\n    ждали:    " << join(want) << "\n";
    failed++;
}

static void expect_stem(const char* word, const char* want) {
    std::string got = stem_token(word);
    if (got == want) {
        std::cout << "OK  stem " << word << "\n";
        return;
    }
    std::cout << "FAIL stem " << word << " -> " << got << ", ждали " << want << "\n";
    failed++;
}

int main() {
    expect_tokens("счёт", "ЦСКА обыграл Зенит со счётом 2:1.",
                  {"цска", "обыграл", "зенит", "со", "счетом", "2:1"});
    expect_tokens("дефис", "Матч прошёл в Санкт-Петербурге.",
                  {"матч", "прошел", "санкт-петербурге"});
    expect_tokens("ё", "Ёлка и ещё один гол.",
                  {"елка", "еще", "один", "гол"});
    expect_tokens("номер", "Игрок №7 забил гол!",
                  {"игрок", "7", "забил", "гол"});
    expect_tokens("числа", "Сезон 2024/2025, серия 3.14 и тайм 45:00.",
                  {"сезон", "2024/2025", "серия", "3.14", "тайм", "45:00"});
    expect_tokens("короткие", "Матч в Москве и дома.",
                  {"матч", "москве", "дома"});
    expect_tokens("буква-цифра", "Форвард COVID-19 пропустил тур.",
                  {"форвард", "covid", "19", "пропустил", "тур"});

    expect_stem("выиграл", "выигр");
    expect_stem("выиграла", "выигр");
    expect_stem("выиграли", "выигр");
    expect_stem("зенит", "зенит");
    expect_stem("зенита", "зенит");
    expect_stem("игрок", "игрок");
    expect_stem("игрока", "игрок");
    expect_stem("игра", "игра");
    expect_stem("стол", "стол");
    expect_stem("столица", "столиц");

    if (failed) {
        std::cout << "провалено: " << failed << "\n";
        return 1;
    }
    std::cout << "юнит-тесты пройдены\n";
    return 0;
}
