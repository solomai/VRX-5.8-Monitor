// SPDX-License-Identifier: GPL-2.0-only
#include "source/file_source.h"

#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace vrx {
namespace {

// A number by a top-level key. Full JSON parsing is not needed: the file is written by Recorder from wifi-sdr.
std::optional<double> number(const std::string &json, const std::string &key) {
    size_t at = json.find('"' + key + '"');
    if (at == std::string::npos) return {};
    at = json.find_first_not_of(" \t\r\n:", at + key.size() + 2);
    if (at == std::string::npos) return {};
    size_t end = json.find_first_of(",} \t\r\n", at);
    if (end == std::string::npos) end = json.size();
    try {
        return std::stod(json.substr(at, end - at));
    } catch (const std::exception &) {
        return {};
    }
}

}  // namespace

void FileSource::run() {
    const auto extension = path_.extension();
    const bool words_as_is = extension == ".u64";
    std::ifstream meta(std::filesystem::path(path_).replace_extension(".json"), std::ios::binary);
    std::ifstream data(path_, std::ios::binary);
    if (!meta || !data) return set_status(VRX_LINK_FAILED, VRX_ERROR_FILE_OPEN);
    const std::string json{std::istreambuf_iterator<char>(meta), {}};
    const auto rate = number(json, "sample_rate"), centre = number(json, "centre_hz");
    if ((!words_as_is && extension != ".cs16") || !rate || !centre || (*rate != 40e6 && *rate != 20e6))
        return set_status(VRX_LINK_FAILED, VRX_ERROR_FILE_FORMAT);

    BankInfo info{.sample_rate = *rate, .centre_hz = *centre};
    info.shift_hz = number(json, "vtx_hz").value_or(*centre) - *centre;
    info.paths = words_as_is ? static_cast<int>(number(json, "paths").value_or(2)) : 1;
    std::vector<uint64_t> words(kBankSamples);
    std::vector<int16_t> pairs(words_as_is ? 0 : 2 * kBankSamples);
    char *into = words_as_is ? reinterpret_cast<char *>(words.data()) : reinterpret_cast<char *>(pairs.data());
    const auto bytes = static_cast<std::streamsize>(words_as_is ? words.size() * 8 : pairs.size() * 2);
    // PREFIX.banks: 32 bytes per bank, the bank number first, the stream number at byte 16. This shows where banks are missing.
    std::ifstream index(std::filesystem::path(path_).replace_extension(".banks"), std::ios::binary);
    Pacer pacer(kBankSamples / *rate, options_.paced);
    set_status(VRX_LINK_RUNNING);
    do {
        data.clear();
        data.seekg(0);
        info.run++;
        index.clear();
        index.seekg(0);
        uint64_t expected = 0;
        uint32_t stream = 0;
        bool any = false;
        while (!stopping() && data.read(into, bytes)) {
            for (size_t i = 0; i < pairs.size() / 2; i++)
                words[i] = pack_word(static_cast<float>(pairs[2 * i]) / 16, static_cast<float>(pairs[2 * i + 1]) / 16, 0, 0);
            info.lost = 0;
            if (std::array<char, 32> entry; index.read(entry.data(), entry.size())) {
                uint64_t number;
                uint32_t its_stream;
                std::memcpy(&number, &entry[0], sizeof number);
                std::memcpy(&its_stream, &entry[16], sizeof its_stream);
                if (any && its_stream != stream) info.run++;
                else if (any && number > expected) info.lost = static_cast<uint32_t>(number - expected);
                expected = number + 1, stream = its_stream;
            }
            uint32_t skipped;
            info.captured = pacer.next(skipped);  // fell behind: skip nothing in the file, only shift the time
            deliver(words.data(), words.size(), info);
            any = true;
        }
        if (!any && !stopping()) return set_status(VRX_LINK_FAILED, VRX_ERROR_FILE_FORMAT);
    } while (options_.loop && !stopping());
    if (!stopping()) set_status(VRX_LINK_ENDED);
}

}  // namespace vrx
