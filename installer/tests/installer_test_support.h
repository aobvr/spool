#pragma once

// Shared by the installer's tests (label "installer"): the build's payload, temporary folders under the build tree, a
// fake older bundle, and checks of what landed on the disk.

#include "Installer.h"

#include <juce_cryptography/juce_cryptography.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>

namespace spool::installer::test
{
    inline std::unique_ptr<Payload> buildPayload()
    {
        juce::String error;
        auto payload = Payload::fromFiles(juce::File(SPOOL_INSTALLER_TEST_PAYLOAD_ZIP),
                                          juce::File(SPOOL_INSTALLER_TEST_PAYLOAD_MANIFEST), error);
        INFO(error.toStdString());
        REQUIRE(payload != nullptr);
        return payload;
    }

    // A fresh, empty folder for one test.
    inline juce::File freshFolder(const juce::String& name)
    {
        const juce::File folder = juce::File(SPOOL_INSTALLER_TEST_DIR).getChildFile(name);
        folder.deleteRecursively();
        // Tests run in parallel, and two that make the shared parent at once may see the other's ERROR_ALREADY_EXISTS.
        for (int attempt = 0; attempt < 5 && !folder.isDirectory(); ++attempt)
            folder.createDirectory();
        REQUIRE(folder.isDirectory());
        return folder;
    }

    // An older bundle as a previous release left it: its moduleinfo.json (with JUCE's trailing commas) and a module.
    inline void makeOldBundle(const juce::File& folder, const juce::String& bundle, const juce::String& version)
    {
        const juce::File root = folder.getChildFile(bundle);
        REQUIRE(root.getChildFile("Contents/Resources").createDirectory());
        REQUIRE(root.getChildFile("Contents/Resources/moduleinfo.json")
                    .replaceWithText("{\n  \"Name\": \"Spool Deck\",\n  \"Version\": \"" + version
                                     + "\",\n  \"Factory Info\": {\n    \"Vendor\": \"Spool\",\n  },\n}\n"));
        REQUIRE(root.getChildFile("Contents/x86_64-win").createDirectory());
        REQUIRE(root.getChildFile("Contents/x86_64-win/old module.vst3").replaceWithText("the old module"));
    }

    // Every file of the payload is in `folder`, byte for byte (its SHA-256), and nothing else is in its bundles.
    inline void requireInstalled(const Payload& payload, const juce::File& folder)
    {
        int count = 0;
        for (const auto& file : payload.files())
        {
            const juce::File installed = folder.getChildFile(file.path);
            INFO(installed.getFullPathName().toStdString());
            REQUIRE(installed.existsAsFile());
            CHECK(installed.getSize() == file.size);
            CHECK(juce::SHA256(installed).toHexString() == file.sha256);
            ++count;
        }
        int onDisk = 0;
        for (const auto& bundle : payload.bundles())
            for (const auto& entry : juce::RangedDirectoryIterator(folder.getChildFile(bundle), true, "*", juce::File::findFiles))
            {
                juce::ignoreUnused(entry);
                ++onDisk;
            }
        CHECK(onDisk == count);
    }

    // The names directly in `folder`, sorted.
    inline juce::StringArray namesIn(const juce::File& folder)
    {
        juce::StringArray names;
        for (const auto& entry : juce::RangedDirectoryIterator(folder, false, "*", juce::File::findFilesAndDirectories))
            names.add(entry.getFile().getFileName());
        names.sort(true);
        return names;
    }

    // A link at `link` to the folder `target`: a junction on Windows (as this PC's VST3 folder is), a symbolic link
    // on macOS.
    inline bool makeLink(const juce::File& link, const juce::File& target)
    {
       #if JUCE_WINDOWS
        juce::ChildProcess mklink;
        if (!mklink.start(juce::StringArray{"cmd.exe", "/c", "mklink", "/J", link.getFullPathName(), target.getFullPathName()}))
            return false;
        mklink.readAllProcessOutput();
        mklink.waitForProcessToFinish(20000);
       #else
        target.createSymbolicLink(link, false);
       #endif
        return link.isDirectory() && link.isSymbolicLink();
    }

    // The folder an install makes, named for the product ("Spool", or "Spool Dev" in a development build): the only
    // kind the installer deletes once it is empty.
    inline juce::String productFolder()
    {
        return Product::thisBuild().name;
    }

    inline Target targetFor(const juce::File& folder, const juce::File& recordFile)
    {
        Target target;
        target.folder = folder;
        target.records = fileRecordStore(recordFile);
        target.loadedBy = [](const juce::Array<juce::File>&) { return juce::StringArray(); };
        return target;
    }
}
