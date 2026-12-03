// kz4ap-word-spaces: the segmental decoder's word spaces read again (segmental/word_space.hpp) on a decode already made, for
// measuring the reader's settings without decoding again. In: a bench result written with --symbol-times (decoded with
// --set word_space_mode=0, so its symbols are the search's, after the error sign) or a live --decoded file. Out: the same file with
// each track's text and symbols those the reader gives the whole list at once (the decoder reads it in pieces as it is published,
// lookback_letters behind the newest change, so the two can differ where a boundary was settled early). Score the result with
// kz4ap-bench --labels LABELS.json --score-decoded OUT.json.
//   kz4ap-word-spaces IN.json OUT.json [--set NAME=VALUE ...] [--lm ROWS.txt]   (--set: a segmental setting, word_space_* as
//   kz4ap-bench's; --lm: a model's rows from kz4ap-word-lm --rows in place of the compiled model)
#include "viterbi_json.hpp"

#include "kz4ap/segmental/config.hpp"
#include "kz4ap/segmental/word_space.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::segmental;

int main(int argc, char** argv) {
    try {
        std::vector<std::string> files;
        SegmentalConfig config;
        std::string lm_file;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--lm") {
                if (i + 1 >= argc) throw std::runtime_error("--lm needs a file");
                lm_file = argv[++i];
            } else if (a == "--set") {
                if (i + 1 >= argc) throw std::runtime_error("--set needs NAME=VALUE");
                bench::apply_segmental_setting(config, argv[++i]);
            } else if (!a.empty() && a[0] == '-') {
                throw std::runtime_error("unknown option " + a);
            } else {
                files.push_back(a);
            }
        }
        if (files.size() != 2) throw std::runtime_error("usage: kz4ap-word-spaces IN.json OUT.json [--set NAME=VALUE ...]");
        validate(config.word_space);
        // --lm: a model's rows as plain text (kz4ap-word-lm --rows) in place of the compiled one, for comparing models.
        std::unique_ptr<CharLm> lm;
        if (!lm_file.empty()) {
            std::ifstream f(lm_file, std::ios::binary);
            if (!f) throw std::runtime_error("cannot open " + lm_file);
            const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            lm = std::make_unique<CharLm>(CharLm::from_text(text));
        }
        std::ifstream in(files[0]);
        if (!in) throw std::runtime_error("cannot open " + files[0]);
        nlohmann::json j = nlohmann::json::parse(in);
        for (auto& t : j.at("tracks")) {
            if (!t.contains("symbols")) continue;
            std::vector<DecodedSymbol> raw;
            for (const auto& s : t.at("symbols")) {
                DecodedSymbol d;
                d.text = s.at(0).get<std::string>();
                d.probability = 1.0f;
                d.start_s = s.at(1).is_null() ? 0.0 : s.at(1).get<double>();
                d.end_s = s.at(2).is_null() ? 0.0 : s.at(2).get<double>();
                raw.push_back(std::move(d));
            }
            if (config.word_space.mode == 0) continue;
            WordSpaceReader reader(config.word_space, lm_file.empty() ? CharLm::compiled() : *lm);
            reader.update(raw, 0);
            std::string text;
            nlohmann::json symbols = nlohmann::json::array();
            for (const DecodedSymbol& d : reader.out()) {
                text += d.text;
                symbols.push_back({d.text, d.start_s, d.end_s});
            }
            t["text"] = text;
            t["symbols"] = std::move(symbols);
        }
        std::ofstream out(files[1]);
        if (!out) throw std::runtime_error("cannot write " + files[1]);
        out << j.dump() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-word-spaces: %s\n", e.what());
        return 1;
    }
}
