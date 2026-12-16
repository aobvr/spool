// The Deck window's lines for the export print (T3.05; DESIGN 6.8.3, 6.8.4, 8.8), from the view-model alone:
//   - PRINT ON EXPORT with its target, and the instruction line that offers to arm it or says it is armed;
//   - the Print panel's pre-fader line, always;
//   - the last export's tile: a provisional print, the print, PRINT INCOMPLETE in the warning colour, a skipped or
//     failed render, its notes, and the export's own key once analysed;
//   - the EFFECT render notes ("N s of slowed audio were cut at the end", "speed-up played at 1.00x from bar X").

#include "DeckViewModel.h"
#include "deck_test_support.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace spool::deck;
using namespace spool::deck::view;

namespace
{
    constexpr double kRate = 48000.0;

    Inputs tapeAt(double hostBpm, double speedCents)
    {
        Inputs in;
        in.status.sampleRate = kRate;
        in.status.maxBlock = 512;
        in.status.latencySamples = 66;
        in.status.block.hostTempoValid = 1;
        in.status.block.hostBpm = hostBpm;
        in.status.effectiveBpm = hostBpm;
        in.status.block.restLag = 66;
        in.settings.speedCents = speedCents;
        in.status.speedCents = speedCents;
        in.settings.mode = DeckMode::Tape;
        in.status.mode = static_cast<int>(DeckMode::Tape);
        in.status.tapeEffective = 1;
        in.status.block.tapeEngaged = 1;
        in.status.block.tapeRequested = 1;
        in.status.block.ringReady = 1;
        in.status.block.playing = 1;
        in.status.block.engineState = static_cast<int>(EngineState::Behind);
        in.status.block.corridor = static_cast<std::int64_t>(60.0 * kRate);
        in.status.placement = static_cast<int>(Placement::Master);
        in.status.notificationSeen = 1;
        return in;
    }

    bool hasLine(const View& v, const std::string& text)
    {
        for (const auto& line : v.lines)
            if (line.text == text)
                return true;
        return false;
    }
}

TEST_CASE("export view: PRINT ON EXPORT with its target, and the line that offers to arm it", "[deck][export-view]")
{
    const double down = 1200.0 * std::log2(140.0 / 150.0);
    Inputs in = tapeAt(150.0, down);
    View v = makeView(in);
    CHECK_FALSE(v.printArmed);
    CHECK(v.printArm == "PRINT ON EXPORT 140.000");
    CHECK(hasLine(v, "Export: FL's file is the 150.000 BPM original. Spool writes the 140.000 BPM print if armed: arm PRINT "
                     "ON EXPORT, or drop FL's file on Print."));

    const Edit arm = setPrintArmed(in, true);
    REQUIRE(arm.hasSetting("printArmed"));
    CHECK(static_cast<bool>(arm.setting("printArmed")));
    CHECK_FALSE(static_cast<bool>(setPrintArmed(in, false).setting("printArmed")));

    in.settings.printArmed = true;
    in.status.printArmed = 1;
    v = makeView(in);
    CHECK(v.printArmed);
    CHECK(v.printArm == "PRINT ON EXPORT 140.000 [armed]");
    CHECK(hasLine(v, "Export: FL's file is the 150.000 BPM original. Spool writes the 140.000 BPM print (PRINT ON EXPORT is armed)."));

    // Stored armed but suspended (a reopened save waiting for its resume, 11.2): not armed in effect.
    in.status.printArmed = 0;
    CHECK(makeView(in).printArm == "PRINT ON EXPORT 140.000");
}

TEST_CASE("export view: the pre-fader line is always there", "[deck][export-view]")
{
    for (const double speed : {0.0, 119.44})
    {
        const View v = makeView(tapeAt(140.0, speed));
        CHECK(v.printPreFader == "The export print is taken before the Master's fader, EQ and pan: keep them neutral, or print FL's "
                                 "exported file.");
    }
}

TEST_CASE("export view: the last export's tile", "[deck][export-view]")
{
    using Status = PrintService::ExportResult::Status;
    Inputs in = tapeAt(140.0, 119.44);
    CHECK(makeView(in).exportPrint.empty());

    PrintService::ExportResult& e = in.exportPrint;
    e.file = juce::File(spool::test::deck::platformPath("C:\\prints\\beat\\beat 2026-12-12 1412 [140-150bpm +119c].wav"));
    e.sampleRate = 48000;
    e.frames = 8064000;
    e.peak = 0.5;

    SECTION("capturing, then provisional")
    {
        e.status = Status::Capturing;
        View v = makeView(in);
        REQUIRE(v.exportPrint.size() == 1);
        CHECK(v.exportPrint[0].text == "export print: capturing the export ...");
        e.provisional = true;
        v = makeView(in);
        REQUIRE(v.exportPrint.size() == 2);
        CHECK(v.exportPrint[0].text == "export print, provisional: beat 2026-12-12 1412 [140-150bpm +119c].wav");
        CHECK(v.exportPrint[1].text == "2:48.000, peak -6.0 dBFS; written again if the export goes on");
    }

    SECTION("done, with its notes and the export's key once analysed")
    {
        e.status = Status::Done;
        e.notes.add("speed moved during the export at bar 9; this print is at +119.44 c");
        e.analysisId = 4;
        in.exportAnalysis.id = 4;
        in.exportAnalysis.state = AnalysisService::CaptureResult::State::Done;
        in.exportAnalysis.key.valid = true;
        in.exportAnalysis.key.best.key = spool::keys::Key{9, spool::keys::Mode::Minor};
        const View v = makeView(in);
        REQUIRE(v.exportPrint.size() == 4);
        CHECK(v.exportPrint[0].text == "export print: beat 2026-12-12 1412 [140-150bpm +119c].wav");
        CHECK(v.exportPrint[0].tone == Tone::Accent);
        CHECK(v.exportPrint[1].text == "2:48.000, peak -6.0 dBFS");
        CHECK(v.exportPrint[2].text == "speed moved during the export at bar 9; this print is at +119.44 c");
        CHECK(v.exportPrint[3].text.rfind("key of the export: A min", 0) == 0);
        // A key that named the print is not repeated.
        e.keyInName = true;
        CHECK(makeView(in).exportPrint.size() == 3);
    }

    SECTION("PRINT INCOMPLETE in the warning colour")
    {
        e.status = Status::Incomplete;
        e.message = "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)";
        const View v = makeView(in);
        REQUIRE(v.exportPrint.size() == 2);
        CHECK(v.exportPrint[0].text == "PRINT INCOMPLETE: 1.71 s missing at bar 9 (a jump in the PPQ)");
        CHECK(v.exportPrint[0].tone == Tone::Warning);
    }

    SECTION("skipped and failed")
    {
        e.status = Status::Skipped;
        e.message = "short render skipped";
        View v = makeView(in);
        REQUIRE(v.exportPrint.size() == 1);
        CHECK(v.exportPrint[0].text == "export print: short render skipped");
        e.status = Status::Failed;
        e.message = "could not create the folder";
        v = makeView(in);
        CHECK(v.exportPrint[0].text == "export print failed: could not create the folder");
        CHECK(v.exportPrint[0].tone == Tone::Warning);
    }
}

TEST_CASE("export view: the EFFECT render notes", "[deck][export-view]")
{
    Inputs in = tapeAt(140.0, -119.44);
    in.status.notes = kNoteEffectBacklogCut | kNoteEffectStarved;
    in.status.effectCutSeconds = 0.6446;
    in.status.effectStarvedBar = 17.25;
    const View v = makeView(in);
    REQUIRE(v.notes.size() == 2);
    CHECK(v.notes[0].bit == kNoteEffectBacklogCut);
    CHECK(v.notes[0].text == "0.6 s of slowed audio were cut at the end");
    CHECK(v.notes[1].bit == kNoteEffectStarved);
    CHECK(v.notes[1].text == "speed-up played at 1.00x from bar 17");
}
