// The installer's logic (installer/Installer.h; docs/design/installer.md, "What it guarantees"), label "installer":
// the payload against its manifest, installing into empty and occupied folders, refusing while a program has a bundle
// loaded, putting the old copy back when a step fails, clearing an interrupted run's leftovers, moving and removing an
// install, and the records it keeps.

#include "Installer.h"
#include "Platform.h"
#include "installer_test_support.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <future>
#include <thread>

using namespace spool::installer;
using namespace spool::installer::test;

TEST_CASE("payload: the build's zip and manifest agree, and every file is inside one .vst3 bundle", "[installer]")
{
    const auto payload = buildPayload();
    REQUIRE(payload->bundles().size() == 1);
    CHECK(payload->bundles()[0].endsWith(".vst3"));
    CHECK(payload->files().size() >= 2);  // the module and its moduleinfo.json, at least
    juce::int64 total = 0;
    bool module = false;
    bool info = false;
    for (const auto& file : payload->files())
    {
        CHECK(file.path.startsWith(payload->bundles()[0] + "/Contents/"));
        CHECK(file.sha256.length() == 64);
        total += file.size;
        module = module || file.path.contains("/x86_64-win/") || file.path.contains("/MacOS/");
        info = info || file.path.endsWith("/Contents/Resources/moduleinfo.json");
    }
    CHECK(module);
    CHECK(info);
    CHECK(total == payload->totalBytes());
}

TEST_CASE("payload: a manifest that does not match its zip is refused", "[installer]")
{
    const juce::File zip(SPOOL_INSTALLER_TEST_PAYLOAD_ZIP);
    const juce::String manifest = juce::File(SPOOL_INSTALLER_TEST_PAYLOAD_MANIFEST).loadFileAsString();
    juce::MemoryBlock bytes;
    REQUIRE(zip.loadFileAsData(bytes));
    juce::StringArray lines = juce::StringArray::fromLines(manifest.trimEnd());
    REQUIRE(lines.size() >= 2);
    juce::String error;

    SECTION("a file left out of the manifest")
    {
        lines.remove(0);
        CHECK(Payload::fromMemory(bytes.getData(), bytes.getSize(), lines.joinIntoString("\n"), error) == nullptr);
        CHECK(error.contains("does not list"));
    }
    SECTION("a size that differs")
    {
        const juce::String hash = lines[0].upToFirstOccurrenceOf(" ", false, false);
        const juce::String path = lines[0].fromFirstOccurrenceOf(" ", false, false).fromFirstOccurrenceOf(" ", false, false);
        lines.set(0, hash + " 1 " + path);
        CHECK(Payload::fromMemory(bytes.getData(), bytes.getSize(), lines.joinIntoString("\n"), error) == nullptr);
        CHECK(error.contains("wrong size"));
    }
    SECTION("a path that climbs out of the folder")
    {
        lines.add(juce::String::repeatedString("0", 64) + " 1 Spool Deck.vst3/../evil.dll");
        CHECK(Payload::fromMemory(bytes.getData(), bytes.getSize(), lines.joinIntoString("\n"), error) == nullptr);
        CHECK(error.contains("cannot be read"));
    }
}

TEST_CASE("install: into an empty folder every file arrives as the build made it, and the record says where",
          "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File root = freshFolder("install-empty");
    const juce::File folder = root.getChildFile("VST3/Spool");  // not there yet: the install makes it
    const Target target = targetFor(folder, root.getChildFile("record.json"));
    const Product product = Product::thisBuild();

    std::vector<double> fractions;
    const Outcome outcome = install(*payload, product, target, [&](Step, double fraction, const juce::String&) {
        fractions.push_back(fraction);
    });
    INFO(outcome.message.toStdString());
    REQUIRE(outcome.result == Result::Done);
    CHECK(outcome.cautions.isEmpty());
    requireInstalled(*payload, folder);
    CHECK(namesIn(folder) == payload->bundles());  // no .tmp-, .old- or .part left beside it

    REQUIRE(!fractions.empty());
    CHECK_FALSE(fractions.back() < 1.0);
    for (std::size_t i = 1; i < fractions.size(); ++i)
        CHECK(fractions[i] >= fractions[i - 1]);

    const auto record = target.records->read();
    REQUIRE(record.has_value());
    CHECK(record->version == product.version);
    CHECK(record->folder == folder);
    CHECK(record->bundles == payload->bundles());
    CHECK(record->bytes == payload->totalBytes());

    const Found found = survey(*payload, folder, target.records.get());
    CHECK(found.installedVersion() == product.version);
    REQUIRE(found.inFolder.size() == 1);
}

TEST_CASE("install: over an older copy, which the survey reads as 0.1.0, nothing is left beside the new one",
          "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File folder = freshFolder("install-update");
    const juce::String bundle = payload->bundles()[0];
    makeOldBundle(folder, bundle, "0.1.0");
    REQUIRE(folder.getChildFile("readme of mine.txt").replaceWithText("not Spool's"));

    const Found before = survey(*payload, folder, nullptr);
    REQUIRE(before.inFolder.size() == 1);
    CHECK(before.inFolder[0].version == "0.1.0");
    CHECK(before.installedVersion() == "0.1.0");

    const Outcome outcome = install(*payload, Product::thisBuild(), targetFor(folder, folder.getSiblingFile("update.json")), {});
    INFO(outcome.message.toStdString());
    REQUIRE(outcome.result == Result::Done);
    requireInstalled(*payload, folder);
    CHECK(!folder.getChildFile(bundle).getChildFile("Contents/x86_64-win/old module.vst3").exists());
    juce::StringArray expected{bundle, "readme of mine.txt"};
    expected.sort(true);
    CHECK(namesIn(folder) == expected);
}

TEST_CASE("install: refused, changing nothing, while a program has the old copy loaded", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File folder = freshFolder("install-refused");
    const juce::String bundle = payload->bundles()[0];
    makeOldBundle(folder, bundle, "0.1.0");
    Target target = targetFor(folder, folder.getSiblingFile("refused.json"));
    juce::Array<juce::File> asked;
    target.loadedBy = [&](const juce::Array<juce::File>& files) {
        asked = files;
        return juce::StringArray{"FL Studio (FL64.exe)"};
    };

    const Outcome outcome = install(*payload, Product::thisBuild(), target, {});
    CHECK(outcome.result == Result::Refused);
    CHECK(outcome.programs == juce::StringArray{"FL Studio (FL64.exe)"});
    CHECK(outcome.message.contains("FL Studio (FL64.exe) has"));
    CHECK(outcome.message.contains("Nothing was changed"));
    CHECK(asked.contains(folder.getChildFile(bundle).getChildFile("Contents/x86_64-win/old module.vst3")));
    CHECK(bundleVersion(folder.getChildFile(bundle)) == "0.1.0");
    CHECK(namesIn(folder) == juce::StringArray{bundle});
    CHECK(!target.records->read().has_value());
}

TEST_CASE("install: a step that fails puts the old copy back", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::String failAt = GENERATE(as<juce::String>{}, "write", "verify", "aside", "swap");
    const juce::File folder = freshFolder("install-rollback-" + failAt);
    makeOldBundle(folder, bundle, "0.1.0");
    Target target = targetFor(folder, folder.getSiblingFile("rollback.json"));
    target.allowStep = [&](const juce::String& step) { return !step.startsWith(failAt + " "); };

    const Outcome outcome = install(*payload, Product::thisBuild(), target, {});
    INFO(failAt.toStdString() << ": " << outcome.message.toStdString());
    CHECK(outcome.result == Result::Failed);
    CHECK(!outcome.changed);
    CHECK(outcome.message.contains("Nothing was changed"));
    CHECK(bundleVersion(folder.getChildFile(bundle)) == "0.1.0");
    CHECK(folder.getChildFile(bundle).getChildFile("Contents/x86_64-win/old module.vst3").existsAsFile());
    CHECK(namesIn(folder) == juce::StringArray{bundle});
    CHECK(!target.records->read().has_value());
}

TEST_CASE("install: an old copy that will not delete is a caution, not a failure", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File folder = freshFolder("install-old-stays");
    makeOldBundle(folder, bundle, "0.1.0");
    Target target = targetFor(folder, folder.getSiblingFile("old-stays.json"));
    target.allowStep = [](const juce::String& step) { return !step.startsWith("delete "); };

    const Outcome outcome = install(*payload, Product::thisBuild(), target, {});
    REQUIRE(outcome.result == Result::Done);
    REQUIRE(outcome.cautions.size() == 1);
    CHECK(outcome.cautions[0].contains(".old-"));
    requireInstalled(*payload, folder);
}

TEST_CASE("install: an interrupted run's leftovers are cleared", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File folder = freshFolder("install-leftovers");
    REQUIRE(folder.getChildFile(bundle + ".tmp-0123456789/Contents").createDirectory());
    REQUIRE(folder.getChildFile(bundle + ".tmp-0123456789/Contents/half.part").replaceWithText("half"));
    makeOldBundle(folder, bundle + ".old-9876543210", "0.0.9");

    const Outcome outcome = install(*payload, Product::thisBuild(), targetFor(folder, folder.getSiblingFile("leftovers.json")), {});
    REQUIRE(outcome.result == Result::Done);
    CHECK(outcome.cautions.isEmpty());
    CHECK(namesIn(folder) == juce::StringArray{bundle});
}

TEST_CASE("install: into another folder moves the install, removing the copy in the recorded one", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("install-move");
    const juce::File first = root.getChildFile("first").getChildFile(productFolder());
    const juce::File second = root.getChildFile("second").getChildFile(productFolder());
    const juce::File record = root.getChildFile("move.json");

    REQUIRE(install(*payload, Product::thisBuild(), targetFor(first, record), {}).result == Result::Done);
    REQUIRE(first.getChildFile(bundle).isDirectory());

    // The previous folder is checked for loaded modules too.
    Target target = targetFor(second, record);
    bool askedAboutFirst = false;
    target.loadedBy = [&](const juce::Array<juce::File>& files) {
        for (const auto& file : files)
            askedAboutFirst = askedAboutFirst || file.isAChildOf(first);
        return juce::StringArray();
    };
    const Outcome outcome = install(*payload, Product::thisBuild(), target, {});
    REQUIRE(outcome.result == Result::Done);
    CHECK(askedAboutFirst);
    requireInstalled(*payload, second);
    CHECK(!first.exists());  // its folder was left empty, so it went too
    CHECK(target.records->read()->folder == second);
}

TEST_CASE("remove: deletes the bundles and the record, and the folder only when nothing else is in it", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("remove");
    const juce::File folder = root.getChildFile(productFolder());
    const Target target = targetFor(folder, root.getChildFile("remove.json"));
    REQUIRE(install(*payload, Product::thisBuild(), target, {}).result == Result::Done);

    SECTION("alone in its folder")
    {
        const Outcome outcome = remove(*payload, Product::thisBuild(), target, {});
        INFO(outcome.message.toStdString());
        REQUIRE(outcome.result == Result::Done);
        CHECK(outcome.message.contains("is removed"));
        CHECK(!folder.exists());
        CHECK(!target.records->read().has_value());
    }
    SECTION("beside a file of the user's")
    {
        REQUIRE(folder.getChildFile("notes.txt").replaceWithText("mine"));
        REQUIRE(remove(*payload, Product::thisBuild(), target, {}).result == Result::Done);
        CHECK(namesIn(folder) == juce::StringArray{"notes.txt"});
    }
    SECTION("refused while loaded")
    {
        Target loaded = target;
        loaded.loadedBy = [](const juce::Array<juce::File>&) { return juce::StringArray{"Ableton Live (Live)", "FL Studio (OsxFL)"}; };
        const Outcome outcome = remove(*payload, Product::thisBuild(), loaded, {});
        CHECK(outcome.result == Result::Refused);
        CHECK(outcome.message.contains("Ableton Live (Live) and FL Studio (OsxFL) have"));
        requireInstalled(*payload, folder);
        CHECK(target.records->read().has_value());
    }
}

TEST_CASE("remove: with nothing installed says so and changes nothing", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File folder = freshFolder("remove-nothing");
    const Outcome outcome = remove(*payload, Product::thisBuild(), targetFor(folder, folder.getSiblingFile("nothing.json")), {});
    CHECK(outcome.result == Result::Done);
    CHECK(outcome.message.contains("was not installed"));
    CHECK(folder.isDirectory());
}

TEST_CASE("records: the file store keeps what an install wrote", "[installer]")
{
    const juce::File root = freshFolder("record-file");
    const auto store = fileRecordStore(root.getChildFile("a/b/record.json"));
    CHECK(!store->read().has_value());
    InstallRecord record;
    record.version = "9.8.7";
    record.folder = root.getChildFile("plug-ins");
    record.bundles = {"One.vst3", "Two.vst3"};
    record.bytes = 1234567;
    juce::String error;
    REQUIRE(store->write(record, Product::thisBuild(), error));
    const auto back = store->read();
    REQUIRE(back.has_value());
    CHECK(back->version == "9.8.7");
    CHECK(back->folder == record.folder);
    CHECK(back->bundles == record.bundles);
    CHECK(back->bytes == 1234567);
    REQUIRE(store->erase(error));
    CHECK(!store->read().has_value());
}

#if JUCE_WINDOWS
TEST_CASE("records: the uninstall key holds what Settings > Apps shows", "[installer]")
{
    // A key of the tests' own under HKCU, never the real Uninstall key.
    const juce::String parent = "HKEY_CURRENT_USER\\Software\\Spool Installer Tests";
    const juce::String key = parent + "\\" + juce::Uuid().toString();
    const auto store = registryRecordStore(key);
    CHECK(!store->read().has_value());
    InstallRecord record;
    record.version = "0.2.0";
    record.folder = juce::File("C:\\Program Files\\Common Files\\VST3\\Spool");
    record.bundles = {"Spool Deck.vst3"};
    record.uninstaller = juce::File("C:\\Users\\Someone\\AppData\\Local\\Programs\\Spool\\Uninstall Spool.exe");
    record.bytes = 8 * 1024 * 1024;
    juce::String error;
    REQUIRE(store->write(record, Product::thisBuild(), error));

    CHECK(juce::WindowsRegistry::getValue(key + "\\DisplayName") == Product::thisBuild().pluginName);
    CHECK(juce::WindowsRegistry::getValue(key + "\\DisplayVersion") == "0.2.0");
    CHECK(juce::WindowsRegistry::getValue(key + "\\UninstallString")
          == "\"C:\\Users\\Someone\\AppData\\Local\\Programs\\Spool\\Uninstall Spool.exe\" --uninstall");
    CHECK(juce::WindowsRegistry::getValue(key + "\\QuietUninstallString").endsWith("--uninstall --silent"));
    CHECK(juce::WindowsRegistry::getValue(key + "\\EstimatedSize") == "8192");
    const auto back = store->read();
    REQUIRE(back.has_value());
    CHECK(back->folder == record.folder);
    CHECK(back->bundles == record.bundles);
    CHECK(back->uninstaller == record.uninstaller);

    REQUIRE(store->erase(error));
    CHECK(!juce::WindowsRegistry::keyExists(key));
    juce::WindowsRegistry::deleteKey(parent);
}
#endif

TEST_CASE("survey: the version comes from moduleinfo.json, trailing commas and all", "[installer]")
{
    const juce::File folder = freshFolder("survey");
    makeOldBundle(folder, "Spool Deck.vst3", "0.1.0");
    CHECK(bundleVersion(folder.getChildFile("Spool Deck.vst3")) == "0.1.0");
    CHECK(bundleVersion(folder.getChildFile("Missing.vst3")).isEmpty());
}

TEST_CASE("loaded check: a module another program maps is found, by that program's name", "[installer]")
{
    // tests/helper/hold.cpp maps the module as a host maps a plug-in (Windows: loaded without running it; macOS: mapped
    // with mmap), says "held", and waits to be killed.
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File folder = freshFolder("loaded");
    const Target target = targetFor(folder, folder.getSiblingFile("loaded.json"));
    REQUIRE(install(*payload, Product::thisBuild(), target, {}).result == Result::Done);
    juce::File module;
    for (const auto& file : payload->files())
        if (file.path.contains("/x86_64-win/") || file.path.contains("/MacOS/"))
            module = folder.getChildFile(file.path);
    REQUIRE(module.existsAsFile());
    CHECK(platform::loadedCheck()({module}).isEmpty());

    juce::ChildProcess holder;
    REQUIRE(holder.start(juce::StringArray{SPOOL_INSTALLER_TEST_HOLDER, module.getFullPathName()}));
    // One byte at a time: on Windows JUCE's read waits until the whole buffer is filled or the program ends.
    juce::String said;
    for (char c = 0; said.length() < 16 && holder.readProcessOutput(&c, 1) == 1 && c != '\n';)
        said += c;
    REQUIRE(said.trim() == "held");

    const juce::StringArray programs = platform::loadedCheck()({module});
    INFO(programs.joinIntoString(", ").toStdString());
    REQUIRE(programs.size() == 1);
    CHECK(programs[0].startsWith("spool_installer_hold"));

    Target real = target;
    real.loadedBy = platform::loadedCheck();
    const Outcome outcome = install(*payload, Product::thisBuild(), real, {});
    CHECK(outcome.result == Result::Refused);
    requireInstalled(*payload, folder);

    holder.kill();
    holder.waitForProcessToFinish(10000);
    for (int i = 0; i < 50 && !platform::loadedCheck()({module}).isEmpty(); ++i)
        juce::Thread::sleep(100);
    CHECK(platform::loadedCheck()({module}).isEmpty());
}

TEST_CASE("remove: a record that names other folders or files is not obeyed", "[installer]")
{
    // A record is a file or registry key other programs of the user can write; an elevated uninstaller acts on it.
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("remove-untrusted");
    const juce::File folder = root.getChildFile("VST3/Spool");
    const Target target = targetFor(folder, root.getChildFile("untrusted.json"));
    REQUIRE(install(*payload, Product::thisBuild(), target, {}).result == Result::Done);

    // Things the record will name, which must survive.
    const juce::File precious = root.getChildFile("VST3/Precious");
    REQUIRE(precious.createDirectory());
    REQUIRE(precious.getChildFile("keep.txt").replaceWithText("keep"));
    REQUIRE(folder.getChildFile("Other.vst3/Contents").createDirectory());
    REQUIRE(root.getChildFile("elsewhere").createDirectory());
    const juce::File planted = root.getChildFile("elsewhere").getChildFile(Product::thisBuild().uninstallerFileName());
    REQUIRE(planted.replaceWithText("not an uninstaller"));

    InstallRecord forged = *target.records->read();
    forged.bundles = {"..\\Precious", "../Precious", "Other.vst3", bundle};
    forged.uninstaller = planted;
    juce::String error;
    REQUIRE(target.records->write(forged, Product::thisBuild(), error));

    const Outcome outcome = remove(*payload, Product::thisBuild(), target, {});
    INFO(outcome.message.toStdString());
    REQUIRE(outcome.result == Result::Done);
    CHECK(!folder.getChildFile(bundle).exists());
    CHECK(precious.getChildFile("keep.txt").existsAsFile());
    CHECK(folder.getChildFile("Other.vst3").isDirectory());
    CHECK(planted.existsAsFile());
    CHECK(outcome.cautions.joinIntoString(" ").contains("Left "));
}

TEST_CASE("install: a folder at or inside a bundle is refused, changing nothing", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("install-nested");
    const juce::File folder = root.getChildFile(productFolder());
    const juce::File record = root.getChildFile("nested.json");
    REQUIRE(install(*payload, Product::thisBuild(), targetFor(folder, record), {}).result == Result::Done);

    for (const juce::File& inside : {folder.getChildFile(bundle), folder.getChildFile(bundle).getChildFile("Contents")})
    {
        const Outcome outcome = install(*payload, Product::thisBuild(), targetFor(inside, record), {});
        INFO(outcome.message.toStdString());
        CHECK(outcome.result == Result::Failed);
        CHECK(outcome.message.contains("inside the plug-in bundle"));
        requireInstalled(*payload, folder);
        CHECK(fileRecordStore(record)->read()->folder == folder);
    }
}

TEST_CASE("install: the recorded folder reached by another path is the same folder, and its new copy stays",
          "[installer]")
{
    // The record names the folder through a link (this PC's VST3 folder is a junction), and the folder is not there
    // yet. Once the install makes it, the "previous" copy is the new one: it must not be removed as a moved install.
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("install-alias");
    const juce::File real = root.getChildFile("real");
    const juce::File alias = root.getChildFile("alias");
    REQUIRE(real.createDirectory());
    REQUIRE(makeLink(alias, real));
    const juce::File record = root.getChildFile("alias.json");
    InstallRecord earlier;
    earlier.version = "0.1.0";
    earlier.folder = alias.getChildFile(productFolder());
    earlier.bundles = {bundle};
    juce::String error;
    REQUIRE(fileRecordStore(record)->write(earlier, Product::thisBuild(), error));

    const juce::File folder = real.getChildFile(productFolder());
    const Outcome outcome = install(*payload, Product::thisBuild(), targetFor(folder, record), {});
    INFO(outcome.message.toStdString());
    REQUIRE(outcome.result == Result::Done);
    requireInstalled(*payload, folder);
    CHECK(fileRecordStore(record)->read()->folder == folder);
    alias.deleteFile();  // the link only
}

TEST_CASE("install: a link where the bundle goes is refused as a failure, not as a program holding it", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("install-link");
    const juce::File elsewhere = root.getChildFile("elsewhere");
    REQUIRE(elsewhere.createDirectory());
    REQUIRE(elsewhere.getChildFile("keep.txt").replaceWithText("keep"));
    const juce::File folder = root.getChildFile(productFolder());
    REQUIRE(folder.createDirectory());
    REQUIRE(makeLink(folder.getChildFile(bundle), elsewhere));

    const Outcome outcome = install(*payload, Product::thisBuild(), targetFor(folder, root.getChildFile("link.json")), {});
    CHECK(outcome.result == Result::Failed);
    CHECK(outcome.programs.isEmpty());
    CHECK(outcome.message.contains("is a link"));
    CHECK(elsewhere.getChildFile("keep.txt").existsAsFile());
    folder.getChildFile(bundle).deleteFile();  // the link only
}

TEST_CASE("install: another run in the same folder makes this one wait its turn, changing nothing", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File root = freshFolder("install-locked");
    const juce::File folder = root.getChildFile(productFolder());
    const Target target = targetFor(folder, root.getChildFile("locked.json"));

    std::promise<void> taken;
    std::promise<void> letGo;
    std::thread other([&] {
        const spool::installer::platform::FolderLock lock(folder);
        REQUIRE(lock.held());
        taken.set_value();
        letGo.get_future().wait();
    });
    taken.get_future().wait();
    const Outcome outcome = install(*payload, Product::thisBuild(), target, {});
    letGo.set_value();
    other.join();
    CHECK(outcome.result == Result::Failed);
    CHECK(outcome.message.contains("Another installer"));
    CHECK(!folder.exists());

    REQUIRE(install(*payload, Product::thisBuild(), target, {}).result == Result::Done);
    CHECK(spool::installer::platform::folderLockName(folder).startsWith("SpoolInstall-"));
    CHECK(spool::installer::platform::folderLockName(folder).length() == 13 + 16);
}

TEST_CASE("install: only an interrupted run's own leftovers are cleared, never a folder of the user's", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File folder = freshFolder("install-leftovers-mine");
    makeOldBundle(folder, bundle + ".old-mine", "0.0.1");
    makeOldBundle(folder, bundle + ".old-0123456789", "0.0.2");
    REQUIRE(install(*payload, Product::thisBuild(), targetFor(folder, folder.getSiblingFile("mine.json")), {}).result
            == Result::Done);
    juce::StringArray expected{bundle, bundle + ".old-mine"};
    expected.sort(true);
    CHECK(namesIn(folder) == expected);
}

TEST_CASE("remove: the folder goes only if it is the product's own and empty", "[installer]")
{
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::File root = freshFolder("remove-keep-folder");
    const juce::File folder = root.getChildFile("VST3");  // a VST3 folder chosen as it is
    const Target target = targetFor(folder, root.getChildFile("keep-folder.json"));
    REQUIRE(install(*payload, Product::thisBuild(), target, {}).result == Result::Done);
    REQUIRE(remove(*payload, Product::thisBuild(), target, {}).result == Result::Done);
    CHECK(folder.isDirectory());
    CHECK(namesIn(folder).isEmpty());
}

TEST_CASE("install: an install recorded in the other scope moves into this one", "[installer]")
{
    // Windows keeps the user's installs in HKCU and the computer's in HKLM; an elevated run finds the user's record,
    // installs for the computer, and the user's record and its copy go.
    const juce::ScopedJuceInitialiser_GUI juce;
    const auto payload = buildPayload();
    const juce::String bundle = payload->bundles()[0];
    const juce::File root = freshFolder("install-scope");
    const juce::File users = root.getChildFile("user").getChildFile(productFolder());
    const juce::File computers = root.getChildFile("computer").getChildFile(productFolder());
    const juce::File userRecord = root.getChildFile("user.json");
    const juce::File computerRecord = root.getChildFile("computer.json");
    REQUIRE(install(*payload, Product::thisBuild(), targetFor(users, userRecord), {}).result == Result::Done);

    Target elevated = targetFor(computers, computerRecord);
    elevated.otherRecords = fileRecordStore(userRecord);
    const Outcome outcome = install(*payload, Product::thisBuild(), elevated, {});
    INFO(outcome.message.toStdString());
    REQUIRE(outcome.result == Result::Done);
    requireInstalled(*payload, computers);
    CHECK(!users.exists());
    CHECK(!userRecord.exists());
    CHECK(fileRecordStore(computerRecord)->read()->folder == computers);

    REQUIRE(remove(*payload, Product::thisBuild(), elevated, {}).result == Result::Done);
    CHECK(!computers.exists());
    CHECK(!computerRecord.exists());
}
