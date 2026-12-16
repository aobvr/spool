// spool_keytool: the Deck's whole-file key analysis from the command line (PLAN T3.06; DESIGN 9.3, 9.6, 9.8). It runs
// the Deck's own AnalysisService (the same decoders, mixdown and spool::analysis code) on each file and writes one JSON
// object per file: the tuning, the best two keys and the margin with every profile, and the tempo helpers. It reads the
// audio files and writes only the JSON it is asked for. tools\rekordbox-compare.py uses it.
//
//   spool_keytool analyse [--json <out.json>] [--list <files.txt>] [<file> ...]
//
// --list names a UTF-8 text file with one path per line. Without --json the JSON goes to the standard output. Exit
// codes: 0 done (files that could not be analysed are in the JSON with their reason), 2 a usage or output error.

#include "AnalysisService.h"

#include "spool_core/Analysis.h"
#include "spool_core/KeyMath.h"

#include <juce_core/juce_core.h>

#include <cstdio>
#include <string>
#include <vector>

namespace
{
    namespace an = spool::analysis;
    namespace keys = spool::keys;
    using spool::deck::AnalysisService;

    constexpr int kExitOk = 0;
    constexpr int kExitUsage = 2;

    constexpr const char* kHelp =
        "spool_keytool analyse [--json <out.json>] [--list <files.txt>] [<file> ...]\n"
        "  The Deck's key analysis of each WAV, AIFF, FLAC or MP3 file, as JSON: tuning, the best two keys and\n"
        "  their margin with each profile (EDMA, bgate, Krumhansl), and the tempo helpers.\n";

    juce::var keyObject(const an::KeyResult& r, an::Profile profile)
    {
        auto* o = new juce::DynamicObject();
        const auto scores = an::scoreKeys(r.chroma, profile);
        o->setProperty("best", juce::String(keys::keyName(scores[0].key)));
        o->setProperty("bestCamelot", juce::String(keys::camelotText(keys::camelotOf(scores[0].key))));
        o->setProperty("r", scores[0].correlation);
        o->setProperty("second", juce::String(keys::keyName(scores[1].key)));
        o->setProperty("secondCamelot", juce::String(keys::camelotText(keys::camelotOf(scores[1].key))));
        o->setProperty("margin", scores[0].correlation - scores[1].correlation);
        return juce::var(o);
    }

    juce::var optionalNumber(const std::optional<double>& value)
    {
        return value.has_value() ? juce::var(*value) : juce::var();
    }

    juce::var fileObject(const AnalysisService::FileResult& r)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("file", r.file.getFullPathName());
        const bool done = r.state == AnalysisService::FileResult::State::Done;
        o->setProperty("state", done ? "done" : "failed");
        if (!done)
        {
            o->setProperty("message", r.message.isNotEmpty() ? r.message : juce::String("not analysed"));
            return juce::var(o);
        }
        o->setProperty("sampleRate", static_cast<int>(r.sampleRate));
        o->setProperty("frames", static_cast<juce::int64>(r.frames));
        o->setProperty("seconds", r.key.seconds);
        o->setProperty("valid", r.key.valid);

        auto* tuning = new juce::DynamicObject();
        tuning->setProperty("cents", r.key.tuning.cents);
        tuning->setProperty("confidence", r.key.tuning.confidence);
        tuning->setProperty("applied", r.key.tuning.applied);
        o->setProperty("tuning", juce::var(tuning));

        if (r.key.valid)
        {
            auto* profiles = new juce::DynamicObject();
            for (const an::Profile p : an::kProfiles)
                profiles->setProperty(juce::String(std::string(an::profileName(p))), keyObject(r.key, p));
            o->setProperty("keys", juce::var(profiles));
            o->setProperty("defaultProfile", juce::String(std::string(an::profileName(an::kDefaultProfile))));
        }

        auto* tempo = new juce::DynamicObject();
        tempo->setProperty("metadata", optionalNumber(r.metadataBpm));
        tempo->setProperty("fileName", optionalNumber(r.fileNameBpm));
        juce::Array<juce::var> loop;
        for (const auto& t : r.loopTempos)
        {
            auto* l = new juce::DynamicObject();
            l->setProperty("bars", t.bars);
            l->setProperty("bpm", t.bpm);
            loop.add(juce::var(l));
        }
        tempo->setProperty("loop", loop);
        o->setProperty("tempo", juce::var(tempo));
        return juce::var(o);
    }

    int run(const juce::StringArray& args)
    {
        if (args.size() < 1 || args[0] != "analyse")
        {
            std::fputs(kHelp, stderr);
            return kExitUsage;
        }
        juce::File jsonOut;
        std::vector<juce::File> files;
        for (int i = 1; i < args.size(); ++i)
        {
            const juce::String& a = args[i];
            if (a == "--json" || a == "--list")
            {
                if (i + 1 >= args.size())
                {
                    std::fprintf(stderr, "%s needs a path\n", a.toRawUTF8());
                    return kExitUsage;
                }
                const juce::File path = juce::File::getCurrentWorkingDirectory().getChildFile(args[++i]);
                if (a == "--json")
                    jsonOut = path;
                else
                {
                    if (!path.existsAsFile())
                    {
                        std::fprintf(stderr, "no list file %s\n", path.getFullPathName().toRawUTF8());
                        return kExitUsage;
                    }
                    juce::StringArray lines;
                    path.readLines(lines);
                    for (const auto& line : lines)
                        if (line.trim().isNotEmpty())
                            files.push_back(juce::File::getCurrentWorkingDirectory().getChildFile(line.trim()));
                }
            }
            else if (a.startsWith("--"))
            {
                std::fprintf(stderr, "unknown option %s\n%s", a.toRawUTF8(), kHelp);
                return kExitUsage;
            }
            else
            {
                files.push_back(juce::File::getCurrentWorkingDirectory().getChildFile(a));
            }
        }

        juce::Array<juce::var> out;
        AnalysisService service;
        for (const auto& file : files)
        {
            service.analyseFile(file);
            while (!service.waitUntilIdle(60000))
            {
            }
            out.add(fileObject(service.resultFor(file)));
        }

        const juce::String text = juce::JSON::toString(juce::var(out), false);
        if (jsonOut == juce::File())
        {
            std::fputs(text.toRawUTF8(), stdout);
            std::fputs("\n", stdout);
            return kExitOk;
        }
        if (!jsonOut.replaceWithText(text, false, false, "\n"))
        {
            std::fprintf(stderr, "could not write %s\n", jsonOut.getFullPathName().toRawUTF8());
            return kExitUsage;
        }
        return kExitOk;
    }
}

#if JUCE_WINDOWS
int wmain(int argc, wchar_t* argv[])
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::String(argv[i]));
    return run(args);
}
#else
// Arguments are UTF-8 off Windows.
int main(int argc, char* argv[])
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::String::fromUTF8(argv[i]));
    return run(args);
}
#endif
