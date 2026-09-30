#pragma once

#include <juce_core/juce_core.h>
#include <vector>

// Lyric scripts a host plug-in can be given without the app: LRC ("[01:23.45]
// text"), SRT ("00:01:23,450 --> 00:01:26,000") or plain text (one cue per
// line, `plainLineSeconds` apart). The result is what the renderer needs: a
// cue's text and start, in seconds.
namespace Host
{
struct ScriptCue
{
    juce::String text;
    double start = 0.0;
};

namespace ScriptParser
{
// "1:23.45", "01:23:45,678", "83.5" -> seconds; -1 when it is not a time.
inline double parseTime(juce::String time)
{
    time = time.trim().replaceCharacter(',', '.');
    if (time.isEmpty()) return -1.0;
    const auto parts = juce::StringArray::fromTokens(time, ":", "");
    if (parts.size() < 1 || parts.size() > 3) return -1.0;
    double seconds = 0.0;
    for (const auto& part : parts)
    {
        if (part.isEmpty() || !part.containsOnly("0123456789.")) return -1.0;
        seconds = seconds * 60.0 + part.getDoubleValue();
    }
    return seconds;
}

inline juce::String stripTags(const juce::String& text)
{
    juce::String result;
    bool inTag = false;
    for (auto c : text)
    {
        if (c == '<' || c == '{') inTag = true;
        else if (c == '>' || c == '}') inTag = false;
        else if (!inTag) result << juce::String::charToString(c);
    }
    return result.trim();
}

inline bool looksLikeSrt(const juce::String& text) { return text.contains("-->"); }

inline bool looksLikeLrc(const juce::String& text)
{
    for (const auto& line : juce::StringArray::fromLines(text))
    {
        const auto trimmed = line.trim();
        if (trimmed.startsWithChar('[') && trimmed.contains("]")
            && parseTime(trimmed.substring(1, trimmed.indexOfChar(']'))) >= 0.0)
            return true;
    }
    return false;
}

inline std::vector<ScriptCue> parseSrt(const juce::String& text)
{
    std::vector<ScriptCue> cues;
    const auto lines = juce::StringArray::fromLines(text);
    for (int i = 0; i < lines.size(); ++i)
    {
        const auto line = lines[i];
        const int arrow = line.indexOf("-->");
        if (arrow < 0) continue;
        const double start = parseTime(line.substring(0, arrow));
        const double end = parseTime(line.substring(arrow + 3).trim().upToFirstOccurrenceOf(" ", false, false));
        if (start < 0.0) continue;
        juce::StringArray words;
        int j = i + 1;
        for (; j < lines.size() && lines[j].trim().isNotEmpty(); ++j)
            words.add(stripTags(lines[j]));
        i = j - 1;
        cues.push_back({ words.joinIntoString(" ").trim(), start });
        // A gap before the next cue clears the screen, as the subtitle would.
        if (end > start)
            cues.push_back({ {}, end });
    }
    // The "clear" cues only matter where the next line does not start right
    // there; drop the ones a following cue already replaces.
    std::stable_sort(cues.begin(), cues.end(), [](const ScriptCue& a, const ScriptCue& b) { return a.start < b.start; });
    std::vector<ScriptCue> result;
    for (size_t i = 0; i < cues.size(); ++i)
    {
        if (cues[i].text.isEmpty() && i + 1 < cues.size() && cues[i + 1].start <= cues[i].start + 1.0e-3)
            continue;
        result.push_back(cues[i]);
    }
    return result;
}

inline std::vector<ScriptCue> parseLrc(const juce::String& text)
{
    std::vector<ScriptCue> cues;
    double offset = 0.0; // [offset:+/-ms]
    for (const auto& raw : juce::StringArray::fromLines(text))
    {
        auto line = raw.trim();
        std::vector<double> times;
        while (line.startsWithChar('['))
        {
            const int close = line.indexOfChar(']');
            if (close < 0) break;
            const auto tag = line.substring(1, close);
            const double time = parseTime(tag);
            if (time >= 0.0) times.push_back(time);
            else if (tag.startsWithIgnoreCase("offset:")) offset = tag.fromFirstOccurrenceOf(":", false, false).getDoubleValue() / 1000.0;
            line = line.substring(close + 1).trimStart();
        }
        if (times.empty()) continue;
        // Enhanced LRC word stamps ("<00:12.00>") are dropped, the line kept.
        const auto lineText = stripTags(line);
        for (const auto time : times)
            cues.push_back({ lineText, juce::jmax(0.0, time - offset) });
    }
    std::stable_sort(cues.begin(), cues.end(), [](const ScriptCue& a, const ScriptCue& b) { return a.start < b.start; });
    return cues;
}

inline std::vector<ScriptCue> parsePlain(const juce::String& text, double secondsPerLine)
{
    std::vector<ScriptCue> cues;
    double at = 0.0;
    for (const auto& line : juce::StringArray::fromLines(text))
    {
        const auto trimmed = line.trim();
        if (trimmed.isEmpty()) { at += secondsPerLine; continue; } // A blank line is a pause.
        cues.push_back({ trimmed, at });
        at += secondsPerLine;
    }
    return cues;
}

inline std::vector<ScriptCue> parse(const juce::String& text, double plainSecondsPerLine = 3.0)
{
    if (looksLikeSrt(text)) return parseSrt(text);
    if (looksLikeLrc(text)) return parseLrc(text);
    return parsePlain(text, plainSecondsPerLine);
}
}
}
