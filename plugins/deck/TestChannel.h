#pragma once

// The Deck's test channel: a VST3 interface that development builds (SPOOL_TEST_FEATURES) expose on the component,
// next to IAudioProcessor, so the fake host's scenarios (tests/fakehost/scenarios/deck_*.cpp) can do what the window
// does and read what the window reads. A raw VST3 host reaches it with
//
//     component->queryInterface(spool::deck::kDeckTestChannelIid, reinterpret_cast<void**>(&channel));
//
// Release builds do not answer that query. The header holds only VST3 base types and DeckStatus, so both the plugin
// (with the VST3 SDK headers JUCE bundles) and the fake host (with the SDK it is built on) include it. Include
// <pluginterfaces/base/funknown.h> first.
//
// Every call is for the host's message thread, as the window's are. A channel the host keeps after the plugin is
// destroyed answers kResultFalse.

#include <pluginterfaces/base/funknown.h>

#include "DeckStatus.h"

namespace spool::deck
{
    enum class TestCommand : Steinberg::int32
    {
        Return = 1,          // the window's Return button (MS1: an immediate resync)
        SetMode = 2,         // value 0: THRU, 1: TAPE (the mode buttons; clears a pending resume)
        Resume = 3,          // the "TAPE ...: resume" button after reopening a TAPE save
        SetSpeedCents = 4,   // value: cents, as typed (kept as the double while the parameter matches it)
        ClearNotes = 5,      // value: the kNote... bits to dismiss
    };

    class IDeckTestChannel : public Steinberg::FUnknown
    {
    public:
        // The window's snapshot. status->size must be sizeof(DeckStatus).
        virtual Steinberg::tresult PLUGIN_API getStatus(DeckStatus* status) = 0;

        // One window action.
        virtual Steinberg::tresult PLUGIN_API command(Steinberg::int32 id, double value) = 0;

        // Stored settings changed as the window changes them: a UTF-8 JSON object with any of the state's SETT keys
        // (DeckSettings.h), for example {"exportRole":"EFFECT","glideMs":20}. kInvalidArgument if it does not parse.
        virtual Steinberg::tresult PLUGIN_API applySettings(const char* utf8Json) = 0;
    };

    // "SpolDeckTestChn1"
    inline constexpr Steinberg::TUID kDeckTestChannelIid = INLINE_UID(0x53706F6C, 0x4465636B, 0x54657374, 0x43686E31);
}
