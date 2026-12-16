// The Deck's placement from the host's track name (DESIGN 6.6.6, measure M28; PLAN T1.09 "placement from the host's
// track name if it arrives"), and the rule that constructing a Deck writes no file (11.4 rule 8, 6.11).
//
// The track name arrives through VST3's IInfoListener on the controller, which JUCE turns into
// updateTrackProperties. FL names its master track "Master"; anything else is a bus or a track. The placement setting
// overrides the name, and with no name and AUTO the window shows the switch (Unknown). FL 26.2 sends the name and the
// colour at construction and at every change, and repeats unchanged calls in bursts of up to 28 (M28): the Deck logs
// one line per change.

#include "deck_support.h"

#include "pluginterfaces/vst/ivstchannelcontextinfo.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>

using namespace deckscenario;

namespace
{
    constexpr Steinberg::int64 kFlDefaultColour = 0xFF716C63; // FL 26.2's default track colour (M28)

    bool sendTrackName(FakeHost& host, const Steinberg::Vst::TChar* name, std::optional<Steinberg::int64> colour = std::nullopt)
    {
        void* object = nullptr;
        if (host.controller()->queryInterface(Steinberg::Vst::ChannelContext::IInfoListener_iid, &object) != Steinberg::kResultOk)
            return false;
        auto* listener = static_cast<Steinberg::Vst::ChannelContext::IInfoListener*>(object);
        const auto list = Steinberg::Vst::HostAttributeList::make();
        list->setString(Steinberg::Vst::ChannelContext::kChannelNameKey, name);
        if (colour.has_value())
            list->setInt(Steinberg::Vst::ChannelContext::kChannelColorKey, *colour);
        const bool ok = listener->setChannelContextInfos(list) == Steinberg::kResultOk;
        listener->release();
        return ok;
    }

    // How many of the host's debug lines (the Deck's log goes there too) contain `text`.
    std::size_t loggedCount(const FakeHost& host, std::string_view text)
    {
        const auto lines = host.debugOutput();
        return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [text](const auto& line) {
            return line.text.find(text) != std::string::npos;
        }));
    }
}

TEST_CASE("deck.placement", "[fakehost-deck]")
{
    useLogFolder("deck.placement");
    FakeHost host;
    REQUIRE(host.load(scenario::requireBundle("deck")));
    const Channel channel(host);
    using spool::deck::Placement;

    CHECK(channel.status().placement == static_cast<int>(Placement::Unknown));
    CHECK(channel.status().trackNameKnown == 0);

    // FL's burst: 28 identical calls, one line.
    for (int i = 0; i < 28; ++i)
        REQUIRE(sendTrackName(host, u"Master", kFlDefaultColour));
    CHECK(channel.status().placement == static_cast<int>(Placement::Master));
    CHECK(channel.status().trackNameKnown == 1);
    host.idle(std::chrono::milliseconds(50));
    CHECK(loggedCount(host, "track name 'Master', colour 0xFF716C63") == 1);

    REQUIRE(sendTrackName(host, u"Insert 3"));
    CHECK(channel.status().placement == static_cast<int>(Placement::Track));

    // The switch wins over the name.
    channel.settings(R"({"placement":"MASTER"})");
    CHECK(channel.status().placement == static_cast<int>(Placement::Master));
    channel.settings(R"({"placement":"AUTO"})");
    CHECK(channel.status().placement == static_cast<int>(Placement::Track));

    host.idle(std::chrono::milliseconds(50));
    CHECK(logged(host, "track name 'Insert 3', colour not given"));
    CHECK(loggedCount(host, "track name") == 2);
    host.unload();
    CHECK(host.errors().empty());
    CHECK(host.juceAssertions() == 0);
}

TEST_CASE("deck.construct", "[fakehost-deck]")
{
    // Its own log folder, empty, whatever SPOOL_LOG_DIR said before.
    const auto folder = scenario::outputDir("deck.construct") / "construct-logs";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder);
    const std::filesystem::path previous = scenario::environmentPath("SPOOL_LOG_DIR");
    const bool hadPrevious = !previous.empty();
    scenario::setEnvironment("SPOOL_LOG_DIR", folder);

    // A scanner's visit: create, read the description and the state, destroy. Nothing written.
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        CHECK(host.getState().has_value());
        CHECK(host.parameters().size() == 6);
        host.unload();
        CHECK(host.errors().empty());
    }
    CHECK(std::filesystem::is_empty(folder));

    // Used: the first log line makes the file.
    {
        FakeHost host;
        REQUIRE(host.load(scenario::requireBundle("deck")));
        REQUIRE(host.prepare({}));
        CHECK(host.release());
        host.unload();
    }
    CHECK(!std::filesystem::is_empty(folder));

    scenario::setEnvironment("SPOOL_LOG_DIR", hadPrevious ? std::optional<std::filesystem::path>(previous) : std::nullopt);
}
