// What every search in experiments/ writes again: rows of a console's answers read from text,
// a set of candidate models scored against them on every core, and the best printed.
// Built by scripts/experiment, which puts this folder and src on the include path.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace search {

// A row of a console's answers: the words asked, then the word it gave, as scripts/ask and
// the experiments' dump scripts write them, one row a line.
struct Row {
    std::vector<uint32_t> in;
    uint32_t out = 0;
};

// Reads rows of `columns` words, the last of them the answer; base 16 for scripts/ask's files
// and 10 for the divider's older "n d m". Stops at `most` rows. Exits if the file is missing
// or a line is short, since a search on half a file gives a number nobody can check.
inline std::vector<Row> load(const char* path, int columns, int base = 16, size_t most = SIZE_MAX) {
    FILE* file = fopen(path, "r");
    if (file == nullptr) {
        fprintf(stderr, "can't open %s\n", path);
        exit(1);
    }
    std::vector<Row> rows;
    char line[512];
    while (rows.size() < most && fgets(line, sizeof line, file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }
        Row row;
        char* at = line;
        for (int column = 0; column < columns; ++column) {
            char* end = nullptr;
            const unsigned long value = strtoul(at, &end, base);
            if (end == at) {
                fprintf(stderr, "%s: a line of fewer than %d words: %s", path, columns, line);
                exit(1);
            }
            at = end;
            if (column + 1 < columns) {
                row.in.push_back(static_cast<uint32_t>(value));
            } else {
                row.out = static_cast<uint32_t>(value);
            }
        }
        rows.push_back(std::move(row));
    }
    fclose(file);
    return rows;
}

// How many of rows[from, to) `answer` gives the console's word for, on every core.
template <typename Answer>
size_t right(const std::vector<Row>& rows, Answer&& answer, size_t from = 0, size_t to = SIZE_MAX) {
    to = std::min(to, rows.size());
    size_t count = 0;
#pragma omp parallel for reduction(+ : count)
    for (size_t i = from; i < to; ++i) {
        count += answer(rows[i]) == rows[i].out;
    }
    return count;
}

// Scores every model against the rows, a model to a core, and prints the best `show` with
// what `describe` says of each, then returns the scores in the models' own order. `answer`
// takes a model and a row and gives the word the model would.
template <typename Model, typename Answer, typename Describe>
std::vector<size_t> rank(const std::vector<Model>& models, const std::vector<Row>& rows,
                         Answer&& answer, Describe&& describe, size_t show = 12) {
    std::vector<size_t> score(models.size());
#pragma omp parallel for schedule(dynamic, 4)
    for (size_t m = 0; m < models.size(); ++m) {
        size_t count = 0;
        for (const Row& row : rows) {
            count += answer(models[m], row) == row.out;
        }
        score[m] = count;
    }
    std::vector<size_t> order(models.size());
    for (size_t m = 0; m < order.size(); ++m) {
        order[m] = m;
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return score[a] > score[b]; });
    printf("%zu models on %zu rows\n", models.size(), rows.size());
    for (size_t k = 0; k < std::min(show, order.size()); ++k) {
        const std::string text = describe(models[order[k]]);
        printf("%7zu (%.2f%%): %s\n", score[order[k]],
               100.0 * double(score[order[k]]) / double(rows.size()), text.c_str());
    }
    return score;
}

} // namespace search
