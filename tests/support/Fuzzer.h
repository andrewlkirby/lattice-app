#pragma once

// Damages a valid file's bytes at random, repeatably: what the parser fuzz tests feed each parser
// (docs/10-review-follow-ups.md, A2).

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace lattice::test
{

class Fuzzer
{
public:
    using Bytes = std::vector<char>;

    explicit Fuzzer(juce::int64 seed) : random(seed) {}

    static Bytes bytesOf(const juce::String& text)
    {
        const auto* p = text.toRawUTF8();
        return {p, p + text.getNumBytesAsUTF8()};
    }
    static Bytes bytesOf(const juce::File& file)
    {
        juce::MemoryBlock block;
        file.loadFileAsData(block);
        const auto* p = static_cast<const char*>(block.getData());
        return {p, p + block.getSize()};
    }
    /** As File::loadFileAsString() reads them. */
    static juce::String textOf(const Bytes& bytes)
    {
        return juce::String::createStringFromData(bytes.data(), static_cast<int>(bytes.size()));
    }

    /** A copy with one to eight edits. */
    Bytes damage(const Bytes& original)
    {
        auto bytes = original;
        for (int edits = 1 + random.nextInt(8); edits > 0; --edits)
            edit(bytes);
        keep(bytes);
        return bytes;
    }

    juce::Random random;

private:
    std::size_t place(std::size_t size) { return size == 0 ? 0 : static_cast<std::size_t>(random.nextInt(static_cast<int>(size))); }

    void edit(Bytes& b)
    {
        const auto at = place(b.size());
        const auto from = b.begin() + static_cast<std::ptrdiff_t>(at);
        const auto some = static_cast<std::ptrdiff_t>(std::min<std::size_t>(b.size() - at, static_cast<std::size_t>(1 + random.nextInt(40))));
        const int kind = random.nextInt(20);
        if (b.empty())
            b.push_back(static_cast<char>(random.nextInt(256)));
        else if (kind < 9)
            changeNumber(b, at);
        else if (kind < 12)
            b[at] = static_cast<char>(random.nextInt(256));
        else if (kind < 14)
            b[at] = static_cast<char>(b[at] ^ (1 << random.nextInt(8)));
        else if (kind < 16)
            b.erase(from, from + some);
        else if (kind < 18)
        {
            const Bytes copy(from, from + some);
            const auto to = b.begin() + static_cast<std::ptrdiff_t>(place(b.size()));
            b.insert(to, copy.begin(), copy.end());
        }
        else if (kind < 19)
            b[at] = "\0\t\n\r \"<>/-.,:;x"[random.nextInt(16)];
        else
            b.resize(at);
    }

    /** The next number in the text becomes one that parsers get wrong. */
    void changeNumber(Bytes& b, std::size_t at)
    {
        static const std::vector<std::string> numbers{
            "0",          "-1",         "1",           "127",         "128",        "255",  "65536",  "2147483647", "2147483648",
            "-2147483648", "4294967296", "1000000000",  "-1000000000", "9007199254740992", "99999999999999999999", "0.0",  "-0.0",
            "1e-300",     "1e300",      "1e999",       "1000000.0",   "-1000000.0", "nan",  "inf",    "0.0000001",  ""};
        const auto digit = [](char c) { return c >= '0' && c <= '9'; };
        auto first = std::find_if(b.begin() + static_cast<std::ptrdiff_t>(at), b.end(), digit);
        if (first == b.end())
            return;
        while (first != b.begin() && (digit(*(first - 1)) || *(first - 1) == '.' || *(first - 1) == '-'))
            --first;
        const auto last = std::find_if(first, b.end(), [&](char c) { return !digit(c) && c != '.' && c != '-'; });
        const auto& with = numbers[static_cast<std::size_t>(random.nextInt(static_cast<int>(numbers.size())))];
        const auto where = b.erase(first, last);
        b.insert(where, with.begin(), with.end());
    }

    /** With LATTICE_FUZZ_KEEP naming a file, each input is written there before it's used: after a
        crash, it holds the one that caused it. */
    static void keep(const Bytes& bytes)
    {
        static const juce::String path = juce::SystemStats::getEnvironmentVariable("LATTICE_FUZZ_KEEP", {});
        if (path.isNotEmpty())
            juce::File(path).replaceWithData(bytes.data(), bytes.size());
    }
};

} // namespace lattice::test
