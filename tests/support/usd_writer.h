#pragma once

// Puts files in the format of Pixar together in which there are numbers and not a text.

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace lctest
{

class UsdWriter
{
public:
    // What is known about something: how it is called, and what it is and where
    using Fields = std::vector<std::pair<std::string, uint64_t>>;

    uint64_t AddWord(const std::string& word);
    uint64_t AddWords(const std::vector<std::string>& words);
    uint64_t AddChildren(const std::vector<std::string>& names);
    uint64_t AddFirstPath(const std::string& path); // of a list of those to which something leads
    uint64_t AddChoice(const std::string& set, const std::string& name);
    uint64_t AddPoints(const std::vector<float>& numbers);
    uint64_t AddIntegers(const std::vector<int32_t>& numbers, bool isPacked);
    // How it is after some times. Only the first one counts.
    uint64_t AddFilm(const std::vector<uint64_t>& values);
    static uint64_t IsThere();

    // Things come behind those in which they are, and their properties behind them.
    void Add(const std::string& path, const Fields& fields);
    std::string Finish();

private:
    uint32_t FindWord(const std::string& word);
    uint64_t AddData(int kind, bool isList, const std::string& data, bool isPacked = false);

    std::string m_data = std::string(88, '\0');
    std::vector<std::string> m_words = {";-)"};
    std::vector<std::pair<std::string, Fields>> m_things;
    std::vector<std::pair<size_t, std::string>> m_paths; // that are only known at the end, and where they belong
};

} // namespace lctest
