#include "Installer.h"

#include "Platform.h"

#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cerrno>
 #include <cstdio>
 #include <cstring>
#endif

#ifndef SPOOL_INSTALLER_PRODUCT
 #error "SPOOL_INSTALLER_PRODUCT and the other product definitions come from installer/CMakeLists.txt"
#endif

namespace spool::installer
{
    // ---- product ----

    Product Product::thisBuild()
    {
        return {SPOOL_INSTALLER_PRODUCT, SPOOL_INSTALLER_PLUGIN_NAME, SPOOL_INSTALLER_VERSION, SPOOL_INSTALLER_PUBLISHER};
    }

    juce::String Product::uninstallerFileName() const
    {
        return "Uninstall " + name + ".exe";
    }

    juce::String megabytes(juce::int64 bytes)
    {
        return juce::String(static_cast<double>(bytes) / (1024.0 * 1024.0), 1) + " MB";
    }

    void writeLog(const juce::File& file, const juce::String& text)
    {
        static std::mutex lock;
        const std::lock_guard<std::mutex> hold(lock);
        if (!file.getParentDirectory().createDirectory())
            return;
        if (file.getSize() > (1 << 20))
        {
            const juce::File older = file.getSiblingFile(file.getFileNameWithoutExtension() + ".old.log");
            older.deleteFile();
            file.moveFileTo(older);
        }
        juce::FileOutputStream out(file);
        if (out.openedOk())
            out << juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S ") << text << "\n";
    }

    // ---- payload ----

    struct Payload::Impl
    {
        std::unique_ptr<juce::InputStream> source;
        std::unique_ptr<juce::ZipFile> zip;
        std::vector<PayloadFile> files;
        std::map<juce::String, int> entryIndex;  // path -> zip entry
        juce::int64 total = 0;
    };

    Payload::Payload() : impl(std::make_unique<Impl>()) {}
    Payload::~Payload() = default;

    namespace
    {
        bool isSafeRelativePath(const juce::String& path)
        {
            if (path.isEmpty() || path.startsWithChar('/') || path.containsChar('\\') || path.containsChar(':'))
                return false;
            for (const auto& part : juce::StringArray::fromTokens(path, "/", {}))
                if (part.isEmpty() || part == "." || part == "..")
                    return false;
            return true;
        }

        juce::String topFolder(const juce::String& path)
        {
            return path.upToFirstOccurrenceOf("/", false, false);
        }

        std::unique_ptr<Payload> failed(juce::String& error, const juce::String& why)
        {
            error = "The installer's payload is damaged: " + why + ".";
            return nullptr;
        }
    }

    std::unique_ptr<Payload> Payload::embedded(juce::String& error)
    {
       #if JUCE_WINDOWS
        // payload.rc: SPOOL_PAYLOAD_ZIP and SPOOL_PAYLOAD_MANIFEST, both RCDATA.
        const auto resource = [](const wchar_t* name, const void*& data, std::size_t& size) {
            HRSRC found = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10));  // RT_RCDATA
            HGLOBAL loaded = found != nullptr ? LoadResource(nullptr, found) : nullptr;
            data = loaded != nullptr ? LockResource(loaded) : nullptr;
            size = found != nullptr ? static_cast<std::size_t>(SizeofResource(nullptr, found)) : 0;
            return data != nullptr && size > 0;
        };
        const void* zip = nullptr;
        const void* manifest = nullptr;
        std::size_t zipBytes = 0;
        std::size_t manifestBytes = 0;
        if (!resource(L"SPOOL_PAYLOAD_ZIP", zip, zipBytes) || !resource(L"SPOOL_PAYLOAD_MANIFEST", manifest, manifestBytes))
        {
            error = "The installer's payload is missing from the program.";
            return nullptr;
        }
        return fromMemory(zip, zipBytes, juce::String::fromUTF8(static_cast<const char*>(manifest), static_cast<int>(manifestBytes)),
                          error);
       #else
        const juce::File resources =
            juce::File::getSpecialLocation(juce::File::currentApplicationFile).getChildFile("Contents/Resources");
        return fromFiles(resources.getChildFile("payload.zip"), resources.getChildFile("manifest.txt"), error);
       #endif
    }

    std::unique_ptr<Payload> Payload::fromMemory(const void* zipData, std::size_t zipBytes, const juce::String& manifest,
                                                 juce::String& error)
    {
        return fromStream(std::make_unique<juce::MemoryInputStream>(zipData, zipBytes, false), manifest, error);
    }

    std::unique_ptr<Payload> Payload::fromFiles(const juce::File& zipFile, const juce::File& manifestFile,
                                                juce::String& error)
    {
        auto stream = std::make_unique<juce::FileInputStream>(zipFile);
        if (!stream->openedOk())
        {
            error = "The installer's payload is missing (" + zipFile.getFullPathName() + ").";
            return nullptr;
        }
        if (!manifestFile.existsAsFile())
        {
            error = "The installer's manifest is missing (" + manifestFile.getFullPathName() + ").";
            return nullptr;
        }
        return fromStream(std::move(stream), manifestFile.loadFileAsString(), error);
    }

    std::unique_ptr<Payload> Payload::fromStream(std::unique_ptr<juce::InputStream> stream, const juce::String& manifest,
                                                 juce::String& error)
    {
        std::unique_ptr<Payload> payload(new Payload());
        auto& impl = *payload->impl;

        // The manifest: "<sha256> <size> <path>" per line; the path may hold spaces.
        for (auto line : juce::StringArray::fromLines(manifest))
        {
            line = line.trimEnd();
            if (line.isEmpty())
                continue;
            const juce::String hash = line.upToFirstOccurrenceOf(" ", false, false);
            const juce::String rest = line.fromFirstOccurrenceOf(" ", false, false);
            const juce::String size = rest.upToFirstOccurrenceOf(" ", false, false);
            const juce::String path = rest.fromFirstOccurrenceOf(" ", false, false);
            if (hash.length() != 64 || !hash.containsOnly("0123456789abcdefABCDEF") || size.isEmpty()
                || !size.containsOnly("0123456789") || !isSafeRelativePath(path)
                || !topFolder(path).endsWithIgnoreCase(".vst3") || !path.containsChar('/'))
                return failed(error, "a manifest line cannot be read (" + line + ")");
            impl.files.push_back({path, hash.toLowerCase(), size.getLargeIntValue()});
            impl.total += impl.files.back().size;
        }
        if (impl.files.empty())
            return failed(error, "the manifest lists no files");

        impl.source = std::move(stream);
        impl.zip = std::make_unique<juce::ZipFile>(*impl.source);
        std::map<juce::String, int> inZip;
        for (int i = 0; i < impl.zip->getNumEntries(); ++i)
        {
            const auto* entry = impl.zip->getEntry(i);
            if (entry == nullptr || entry->filename.endsWithChar('/'))
                continue;  // a folder
            if (entry->isSymbolicLink)
                return failed(error, entry->filename + " is a link");
            inZip[entry->filename] = i;
        }
        for (const auto& file : impl.files)
        {
            const auto found = inZip.find(file.path);
            if (found == inZip.end())
                return failed(error, file.path + " is not in the zip");
            if (impl.zip->getEntry(found->second)->uncompressedSize != file.size)
                return failed(error, file.path + " has the wrong size in the zip");
            impl.entryIndex[file.path] = found->second;
        }
        if (inZip.size() != impl.files.size())
            return failed(error, "the zip holds files the manifest does not list");
        return payload;
    }

    const std::vector<PayloadFile>& Payload::files() const noexcept
    {
        return impl->files;
    }

    juce::StringArray Payload::bundles() const
    {
        juce::StringArray names;
        for (const auto& file : impl->files)
            names.addIfNotAlreadyThere(topFolder(file.path));
        return names;
    }

    juce::int64 Payload::totalBytes() const noexcept
    {
        return impl->total;
    }

    bool Payload::writeFile(const PayloadFile& file, juce::OutputStream& out, juce::String& error) const
    {
        const auto found = impl->entryIndex.find(file.path);
        if (found == impl->entryIndex.end())
        {
            error = file.path + " is not in the payload.";
            return false;
        }
        std::unique_ptr<juce::InputStream> in(impl->zip->createStreamForEntry(found->second));
        if (in == nullptr)
        {
            error = file.path + " cannot be read from the payload.";
            return false;
        }
        juce::HeapBlock<char> buffer(1 << 16);
        juce::int64 written = 0;
        for (;;)
        {
            const int got = in->read(buffer.get(), 1 << 16);
            if (got <= 0)
                break;
            if (!out.write(buffer.get(), static_cast<std::size_t>(got)))
            {
                error = "Writing " + file.path + " failed (is the disk full?).";
                return false;
            }
            written += got;
        }
        if (written != file.size)
        {
            error = file.path + " came out of the payload at " + juce::String(written) + " bytes, not "
                    + juce::String(file.size) + ".";
            return false;
        }
        return true;
    }

    // ---- records ----

    namespace
    {
        class FileRecordStore final : public RecordStore
        {
        public:
            explicit FileRecordStore(juce::File f) : file(std::move(f)) {}

            std::optional<InstallRecord> read() const override
            {
                if (!file.existsAsFile())
                    return std::nullopt;
                const juce::var json = juce::JSON::parse(file.loadFileAsString());
                if (!json.isObject() || json["version"].toString().isEmpty())
                    return std::nullopt;
                InstallRecord record;
                record.version = json["version"].toString();
                record.folder = juce::File(json["folder"].toString());
                if (const auto* names = json["bundles"].getArray())
                    for (const auto& name : *names)
                        record.bundles.add(name.toString());
                if (json["uninstaller"].toString().isNotEmpty())
                    record.uninstaller = juce::File(json["uninstaller"].toString());
                record.bytes = static_cast<juce::int64>(json["bytes"]);
                return record;
            }

            bool write(const InstallRecord& record, const Product& product, juce::String& error) override
            {
                auto* object = new juce::DynamicObject();
                object->setProperty("product", product.name);
                object->setProperty("version", record.version);
                object->setProperty("folder", record.folder.getFullPathName());
                juce::Array<juce::var> names;
                for (const auto& name : record.bundles)
                    names.add(name);
                object->setProperty("bundles", names);
                object->setProperty("uninstaller",
                                    record.uninstaller == juce::File() ? juce::String() : record.uninstaller.getFullPathName());
                object->setProperty("bytes", record.bytes);
                if (!file.getParentDirectory().createDirectory())
                {
                    error = "Cannot create " + file.getParentDirectory().getFullPathName() + ".";
                    return false;
                }
                juce::TemporaryFile temporary(file);
                if (!temporary.getFile().replaceWithText(juce::JSON::toString(juce::var(object))) || !temporary.overwriteTargetFileWithTemporary())
                {
                    error = "Cannot write " + file.getFullPathName() + ".";
                    return false;
                }
                return true;
            }

            bool erase(juce::String& error) override
            {
                if (file.exists() && !file.deleteFile())
                {
                    error = "Cannot delete " + file.getFullPathName() + ".";
                    return false;
                }
                return true;
            }

            juce::String describe() const override { return file.getFullPathName(); }

        private:
            juce::File file;
        };

       #if JUCE_WINDOWS
        // The uninstall key Settings > Apps lists: its documented values, and Spool's own (SpoolBundles).
        class RegistryRecordStore final : public RecordStore
        {
        public:
            explicit RegistryRecordStore(juce::String path) : key(std::move(path)) {}

            std::optional<InstallRecord> read() const override
            {
                const juce::String version = value("DisplayVersion");
                const juce::String folder = value("InstallLocation");
                if (version.isEmpty() || !juce::File::isAbsolutePath(folder))
                    return std::nullopt;
                InstallRecord record;
                record.version = version;
                record.folder = juce::File(folder);
                record.bundles = juce::StringArray::fromTokens(value("SpoolBundles"), "|", {});
                record.bundles.removeEmptyStrings();
                const juce::String uninstaller = value("SpoolUninstaller");
                if (juce::File::isAbsolutePath(uninstaller))
                    record.uninstaller = juce::File(uninstaller);
                record.bytes = value("EstimatedSize").getLargeIntValue() * 1024;
                return record;
            }

            bool write(const InstallRecord& record, const Product& product, juce::String& error) override
            {
                const juce::String program = record.uninstaller.getFullPathName();
                bool ok = set("DisplayName", product.pluginName)
                          && set("DisplayVersion", record.version)
                          && set("Publisher", product.publisher)
                          && set("InstallLocation", record.folder.getFullPathName())
                          && set("SpoolBundles", record.bundles.joinIntoString("|"))
                          && juce::WindowsRegistry::setValue(key + "\\NoModify", static_cast<juce::uint32>(1))
                          && juce::WindowsRegistry::setValue(key + "\\NoRepair", static_cast<juce::uint32>(1))
                          && juce::WindowsRegistry::setValue(key + "\\EstimatedSize",
                                                             static_cast<juce::uint32>((record.bytes + 1023) / 1024));
                if (ok && program.isNotEmpty())
                    ok = set("SpoolUninstaller", program) && set("DisplayIcon", program + ",0")
                         && set("UninstallString", "\"" + program + "\" --uninstall")
                         && set("QuietUninstallString", "\"" + program + "\" --uninstall --silent");
                if (!ok)
                    error = "Cannot write the registry key " + key + ".";
                return ok;
            }

            bool erase(juce::String& error) override
            {
                if (!juce::WindowsRegistry::keyExists(key))
                    return true;
                juce::WindowsRegistry::deleteKey(key);
                if (juce::WindowsRegistry::keyExists(key))
                {
                    error = "Cannot delete the registry key " + key + ".";
                    return false;
                }
                return true;
            }

            juce::String describe() const override { return key; }

        private:
            juce::String value(const char* name) const { return juce::WindowsRegistry::getValue(key + "\\" + name); }
            bool set(const char* name, const juce::String& text) const
            {
                return juce::WindowsRegistry::setValue(key + "\\" + name, text);
            }

            juce::String key;
        };
       #endif
    }

    std::shared_ptr<RecordStore> fileRecordStore(const juce::File& file)
    {
        return std::make_shared<FileRecordStore>(file);
    }

   #if JUCE_WINDOWS
    std::shared_ptr<RecordStore> registryRecordStore(const juce::String& keyPath)
    {
        return std::make_shared<RegistryRecordStore>(keyPath);
    }
   #endif

    // ---- survey ----

    juce::String bundleVersion(const juce::File& bundle)
    {
        // JUCE writes moduleinfo.json with trailing commas, which juce::JSON refuses: read the one field by hand.
        const juce::String text = bundle.getChildFile("Contents/Resources/moduleinfo.json").loadFileAsString();
        const int at = text.indexOf("\"Version\"");
        if (at < 0)
            return {};
        const juce::String after = text.substring(at + 9).trimStart();
        if (!after.startsWithChar(':'))
            return {};
        const juce::String value = after.substring(1).trimStart();
        if (!value.startsWithChar('"'))
            return {};
        const juce::String version = value.substring(1).upToFirstOccurrenceOf("\"", false, false);
        return version.length() <= 32 ? version : juce::String();
    }

    juce::String Found::installedVersion() const
    {
        if (record.has_value())
            return record->version;
        for (const auto& bundle : inFolder)
            if (bundle.version.isNotEmpty())
                return bundle.version;
        return inFolder.empty() ? juce::String() : juce::String("?");
    }

    Found survey(const Payload& payload, const juce::File& folder, const RecordStore* records)
    {
        Found found;
        if (records != nullptr)
            found.record = records->read();
        for (const auto& name : payload.bundles())
        {
            const juce::File bundle = folder.getChildFile(name);
            if (bundle.isDirectory())
                found.inFolder.push_back({name, bundleVersion(bundle)});
        }
        return found;
    }

    // ---- install and remove ----

    bool renameOnly(const juce::File& from, const juce::File& to, juce::String& error)
    {
       #if JUCE_WINDOWS
        if (MoveFileExW(from.getFullPathName().toWideCharPointer(), to.getFullPathName().toWideCharPointer(), 0) != 0)
            return true;
        error = "Cannot rename " + from.getFullPathName() + " to " + to.getFileName() + " (Windows error "
                + juce::String(static_cast<int>(GetLastError())) + ").";
        return false;
       #else
        if (to.exists() || to.isSymbolicLink())
        {
            error = "Cannot rename " + from.getFullPathName() + ": " + to.getFileName() + " is in the way.";
            return false;
        }
        if (std::rename(from.getFullPathName().toRawUTF8(), to.getFullPathName().toRawUTF8()) == 0)
            return true;
        error = "Cannot rename " + from.getFullPathName() + " to " + to.getFileName() + " (" + juce::String(std::strerror(errno)) + ").";
        return false;
       #endif
    }

    namespace
    {
        // Progress over the whole run: each step owns a span of 0 to 1.
        struct Meter
        {
            const Progress& progress;
            void operator()(Step step, double within, const juce::String& detail = {}) const
            {
                if (!progress)
                    return;
                double from = 0.0;
                double to = 0.0;
                switch (step)
                {
                    case Step::Checking: from = 0.0; to = 0.03; break;
                    case Step::Copying: from = 0.03; to = 0.6; break;
                    case Step::Verifying: from = 0.6; to = 0.9; break;
                    case Step::Swapping: from = 0.9; to = 0.95; break;
                    case Step::Registering: from = 0.95; to = 1.0; break;
                    case Step::Removing: from = 0.03; to = 0.95; break;
                }
                progress(step, from + (to - from) * juce::jlimit(0.0, 1.0, within), detail);
            }
        };

        juce::String runId()
        {
            return juce::Uuid().toString().substring(0, 10);
        }

        bool allowed(const Target& target, const juce::String& step)
        {
            return !target.allowStep || target.allowStep(step);
        }

        // Every file under the bundles named in `folder` (the modules a host could have loaded, and the rest).
        void collectFiles(const juce::File& folder, const juce::StringArray& bundles, juce::Array<juce::File>& files)
        {
            for (const auto& name : bundles)
            {
                const juce::File bundle = folder.getChildFile(name);
                if (bundle.isDirectory())
                    for (const auto& entry : juce::RangedDirectoryIterator(bundle, true, "*", juce::File::findFiles))
                        files.add(entry.getFile());
            }
        }

        // Folders an interrupted run left beside the bundles: <bundle>.tmp-<id> and <bundle>.old-<id>.
        juce::Array<juce::File> leftovers(const juce::File& folder, const juce::StringArray& bundles)
        {
            juce::Array<juce::File> found;
            if (!folder.isDirectory())
                return found;
            // Exactly the names a run gives them (runId: ten lower-case hex digits); "Spool Deck.vst3.old-mine" is
            // somebody's own and stays.
            for (const auto& entry : juce::RangedDirectoryIterator(folder, false, "*", juce::File::findDirectories))
            {
                const juce::String name = entry.getFile().getFileName();
                for (const auto& bundle : bundles)
                    for (const char* kind : {".tmp-", ".old-"})
                        if (name.startsWith(bundle + kind))
                        {
                            const juce::String id = name.substring(bundle.length() + 5);
                            if (id.length() == 10 && id.containsOnly("0123456789abcdef") && !entry.getFile().isSymbolicLink())
                                found.add(entry.getFile());
                        }
            }
            return found;
        }

        // The nearest folder at or above `folder` that exists (for free space).
        juce::File existingAncestor(juce::File folder)
        {
            while (!folder.isDirectory() && folder.getParentDirectory() != folder)
                folder = folder.getParentDirectory();
            return folder;
        }

        juce::String programList(const juce::StringArray& programs)
        {
            if (programs.size() <= 1)
                return programs.joinIntoString("");
            juce::StringArray first(programs);
            const juce::String last = first[first.size() - 1];
            first.remove(first.size() - 1);
            return first.joinIntoString(", ") + " and " + last;
        }

        Outcome refusedLoaded(const Product& product, const juce::StringArray& programs, bool removing)
        {
            Outcome outcome;
            outcome.result = Result::Refused;
            outcome.programs = programs;
            outcome.message = programList(programs) + (programs.size() == 1 ? " has " : " have ") + product.pluginName
                              + " loaded, so it cannot be " + (removing ? "removed" : "replaced")
                              + ". Nothing was changed.";
            return outcome;
        }

        Outcome failure(const juce::String& message, bool changed = false)
        {
            Outcome outcome;
            outcome.result = Result::Failed;
            outcome.message = message;
            outcome.changed = changed;
            return outcome;
        }

        // Copies a program by its bytes (not with CopyFile, which would carry the download's zone mark to the copy).
        bool copyProgram(const juce::File& from, const juce::File& to, juce::String& error)
        {
            juce::FileInputStream in(from);
            if (!in.openedOk())
            {
                error = "Cannot read " + from.getFullPathName() + ".";
                return false;
            }
            juce::TemporaryFile temporary(to);
            {
                juce::FileOutputStream out(temporary.getFile());
                if (!out.openedOk() || out.writeFromInputStream(in, -1) != from.getSize() || !out.getStatus().wasOk())
                {
                    error = "Cannot write " + to.getFullPathName() + ".";
                    return false;
                }
                out.flush();
            }
            if (!temporary.overwriteTargetFileWithTemporary())
            {
                error = "Cannot write " + to.getFullPathName() + ".";
                return false;
            }
            return true;
        }

        // A bundle renamed aside (<name>.old-<id>) is deleted. Its Windows module is renamed first (as install.ps1's
        // Remove-RetiredBundle does), so if the folder will not go a scanner still finds no .vst3 file in it.
        bool retire(const juce::File& aside)
        {
            const juce::File contents = aside.getChildFile("Contents");
            const juce::File binaries = contents.getChildFile("x86_64-win");
            if (!aside.isSymbolicLink() && !contents.isSymbolicLink() && !binaries.isSymbolicLink() && binaries.isDirectory())
                for (const auto& entry : juce::RangedDirectoryIterator(binaries, false, "*.vst3", juce::File::findFiles))
                {
                    juce::String ignored;
                    renameOnly(entry.getFile(), entry.getFile().getSiblingFile(entry.getFile().getFileName() + ".old"), ignored);
                }
            return aside.deleteRecursively();
        }

        // Renames `bundle` aside and deletes it; a bundle that will not delete stays as <name>.old-<id>, a caution.
        bool removeBundle(const juce::File& bundle, const juce::String& id, const Target& target, Outcome& outcome,
                          juce::String& error)
        {
            const juce::File old = bundle.getSiblingFile(bundle.getFileName() + ".old-" + id);
            if (!allowed(target, "aside " + bundle.getFileName()))
            {
                error = "Cannot rename " + bundle.getFullPathName() + " (test).";
                return false;
            }
            if (!renameOnly(bundle, old, error))
                return false;
            if (!allowed(target, "delete " + old.getFileName()) || !retire(old))
                outcome.cautions.add("Could not delete " + old.getFullPathName() + "; delete it by hand.");
            return true;
        }

        // A record is a registry key or a file that other programs of the same user can write, and an elevated
        // uninstaller acts on it, so nothing in it is taken on trust. Only bundle names this installer carries are
        // used: one path component ending in .vst3, no separators, no "..".
        juce::StringArray trustedBundles(const juce::StringArray& recorded, const Payload& payload)
        {
            const juce::StringArray carried = payload.bundles();
            juce::StringArray names;
            for (const auto& name : recorded)
                if (name.endsWithIgnoreCase(".vst3") && !name.containsAnyOf("/\\:") && name != ".." && name != "."
                    && carried.contains(name))
                    names.addIfNotAlreadyThere(name);
            return names.isEmpty() ? carried : names;
        }

        // The recorded uninstaller is deleted only where an install puts it: <uninstaller folder>\<Uninstall name>.exe,
        // for the user's install or the computer's (or the folder this run was given).
        bool trustedUninstaller(const juce::File& program, const Product& product, const Target& target)
        {
            const juce::String name = product.uninstallerFileName();
            for (const juce::File& folder : {target.uninstallerFolder, platform::uninstallerFolder(product, false),
                                             platform::uninstallerFolder(product, true)})
                if (folder != juce::File() && program == folder.getChildFile(name))
                    return true;
            return false;
        }

        // Deletes a folder the installer made, once it is empty: only one named for the product (never the VST3 folder
        // itself, never a link or junction), and only when it can be listed and holds nothing.
        void deleteIfEmpty(const juce::File& folder, const Product& product)
        {
            // (A junction would go even with files behind it, hence the link test; a folder with anything in it never
            // goes, since only an empty one can be deleted without deleting what is in it.)
            if (folder.getFileName() == product.name && folder.isDirectory() && !folder.isSymbolicLink()
                && folder.getNumberOfChildFiles(juce::File::findFilesAndDirectories) == 0)
                folder.deleteFile();
        }

        // A folder at or inside a plug-in bundle: installing there would nest one bundle in another.
        juce::File enclosingBundle(const juce::File& folder)
        {
            for (juce::File at = folder; at.getParentDirectory() != at; at = at.getParentDirectory())
                if (at.getFileName().endsWithIgnoreCase(".vst3"))
                    return at;
            return {};
        }

        // The recorded install: this run's store first, then the other scope's (Windows: HKCU and HKLM).
        struct Recorded
        {
            std::optional<InstallRecord> record;
            RecordStore* store = nullptr;
        };
        Recorded findRecord(const Target& target)
        {
            for (RecordStore* store : {target.records.get(), target.otherRecords.get()})
                if (store != nullptr)
                    if (auto record = store->read(); record.has_value())
                        return {std::move(record), store};
            return {};
        }

        // Deletes an uninstaller a record named, when an install put it there and it is not this program.
        void deleteUninstaller(const juce::File& program, const Product& product, const Target& target, Outcome& outcome)
        {
            if (program == juce::File() || !program.existsAsFile())
                return;
            if (!trustedUninstaller(program, product, target))
            {
                outcome.cautions.add("Left " + program.getFullPathName()
                                     + " alone: the record names it, but an install never puts the uninstaller there.");
                return;
            }
            if (!program.deleteFile())
            {
                outcome.cautions.add("Could not delete " + program.getFullPathName() + ".");
                return;
            }
            deleteIfEmpty(program.getParentDirectory(), product);
        }
    }

    Outcome install(const Payload& payload, const Product& product, const Target& target, const Progress& progress)
    {
        const Meter meter{progress};
        meter(Step::Checking, 0.0);
        const juce::File folder = target.folder;
        const juce::StringArray bundles = payload.bundles();
        if (!juce::File::isAbsolutePath(folder.getFullPathName()) || folder.existsAsFile())
            return failure(folder.getFullPathName() + " is not a folder. Nothing was changed.");
        if (const juce::File inside = enclosingBundle(folder); inside != juce::File())
            return failure(folder.getFullPathName() + " is inside the plug-in bundle " + inside.getFileName()
                           + ". Choose the folder that holds the bundles. Nothing was changed.");

        const platform::FolderLock lock(folder);
        if (!lock.held())
            return failure("Another installer is working in " + folder.getFullPathName()
                           + ". Let it finish, then try again. Nothing was changed.");

        const Recorded recorded = findRecord(target);
        const std::optional<InstallRecord>& record = recorded.record;
        juce::File previous;
        juce::StringArray previousBundles;
        if (record.has_value() && juce::File::isAbsolutePath(record->folder.getFullPathName())
            && !platform::sameFolder(record->folder, folder) && enclosingBundle(record->folder) == juce::File())
        {
            previous = record->folder;
            previousBundles = trustedBundles(record->bundles, payload);
        }

        for (const auto& name : bundles)
            if (folder.getChildFile(name).isSymbolicLink())
                return failure(folder.getChildFile(name).getFullPathName()
                               + " is a link; the installer never replaces or follows one. Nothing was changed.");

        // No program may have anything loaded that this run replaces or removes, here or in the previous folder.
        const juce::Array<juce::File> stale = leftovers(folder, bundles);
        juce::Array<juce::File> files;
        collectFiles(folder, bundles, files);
        for (const auto& left : stale)
            for (const auto& entry : juce::RangedDirectoryIterator(left, true, "*", juce::File::findFiles))
                files.add(entry.getFile());
        if (previous != juce::File())
            collectFiles(previous, previousBundles, files);
        if (target.loadedBy)
            if (const juce::StringArray programs = target.loadedBy(files); !programs.isEmpty())
                return refusedLoaded(product, programs, false);

        const juce::int64 needed = payload.totalBytes() + (1 << 20);
        const juce::File volume = existingAncestor(folder);
        if (const juce::int64 free = volume.getBytesFreeOnVolume(); free > 0 && free < needed)
            return failure("There is not enough space on the disk of " + folder.getFullPathName() + " ("
                           + megabytes(needed) + " needed, " + megabytes(free) + " free). Nothing was changed.");
        meter(Step::Checking, 0.5);

        Outcome outcome;
        juce::String error;
        for (const auto& left : stale)
            if (!retire(left))
                outcome.cautions.add("Could not delete " + left.getFullPathName() + ", left by an earlier run.");
        const bool folderWasThere = folder.isDirectory();
        if (!folder.createDirectory() && !folder.isDirectory())
            return failure("Cannot create " + folder.getFullPathName() + ". Nothing was changed.");
        meter(Step::Checking, 1.0);

        // Unpack every file beside its bundle's place: <bundle>.tmp-<id>/..., each file as <name>.part until checked.
        const juce::String id = runId();
        const auto temporaryOf = [&](const juce::String& bundle) { return folder.getChildFile(bundle + ".tmp-" + id); };
        const auto partOf = [&](const PayloadFile& file) {
            const juce::String bundle = file.path.upToFirstOccurrenceOf("/", false, false);
            const juce::String inside = file.path.fromFirstOccurrenceOf("/", false, false);
            return temporaryOf(bundle).getChildFile(inside + ".part");
        };
        // Takes away what this run made: its temporary bundles, and the folder if it made it and it is empty again.
        const auto cleanTemporaries = [&] {
            for (const auto& bundle : bundles)
                temporaryOf(bundle).deleteRecursively();
            if (!folderWasThere)
                deleteIfEmpty(folder, product);
        };

        juce::int64 done = 0;
        for (const auto& file : payload.files())
        {
            const juce::File part = partOf(file);
            bool ok = part.getParentDirectory().createDirectory();
            if (ok)
            {
                juce::FileOutputStream out(part);
                ok = out.openedOk() && payload.writeFile(file, out, error);
                if (ok)
                {
                    out.flush();
                    ok = out.getStatus().wasOk();
                    if (!ok)
                        error = "Writing " + part.getFullPathName() + " failed: " + out.getStatus().getErrorMessage();
                }
                else if (error.isEmpty())
                    error = "Cannot write " + part.getFullPathName() + ".";
            }
            else
                error = "Cannot create " + part.getParentDirectory().getFullPathName() + ".";
            if (!ok || !allowed(target, "write " + file.path))
            {
                cleanTemporaries();
                return failure((error.isNotEmpty() ? error : "Writing " + file.path + " failed (test).")
                               + " Nothing was changed.");
            }
            done += file.size;
            meter(Step::Copying, static_cast<double>(done) / static_cast<double>(juce::jmax<juce::int64>(1, payload.totalBytes())),
                  megabytes(done) + " of " + megabytes(payload.totalBytes()));
        }

        // Read every file back and check it, then give each its name.
        int checked = 0;
        const int count = static_cast<int>(payload.files().size());
        for (const auto& file : payload.files())
        {
            const juce::File part = partOf(file);
            const juce::String hash = juce::SHA256(part).toHexString();
            if (part.getSize() != file.size || !hash.equalsIgnoreCase(file.sha256) || !allowed(target, "verify " + file.path))
            {
                cleanTemporaries();
                return failure(file.path + " did not come out as the build made it (its SHA-256 differs). Nothing was changed.");
            }
            ++checked;
            meter(Step::Verifying, static_cast<double>(checked) / count,
                  "Checked " + juce::String(checked) + " of " + juce::String(count) + " files");
        }
        for (const auto& file : payload.files())
        {
            const juce::File part = partOf(file);
            const juce::File named = part.getSiblingFile(part.getFileNameWithoutExtension());
            if (!renameOnly(part, named, error))
            {
                cleanTemporaries();
                return failure(error + " Nothing was changed.");
            }
            platform::prepareUnpackedFile(named, file.path);
        }
        for (const auto& bundle : bundles)
            if (!platform::verifyBundleSignature(temporaryOf(bundle), error))
            {
                cleanTemporaries();
                return failure(error + " Nothing was changed.");
            }

        // Swap: the installed bundle aside, the new one in; any failure puts back what was swapped.
        meter(Step::Swapping, 0.0);
        struct Swapped
        {
            juce::File placed;
            juce::File aside;  // the old bundle, or none
        };
        std::vector<Swapped> swapped;
        const auto rollBack = [&](const juce::String& why) {
            bool clean = true;
            for (auto it = swapped.rbegin(); it != swapped.rend(); ++it)
            {
                juce::String ignored;
                if (it->placed.exists())
                    clean = it->placed.deleteRecursively() && clean;
                if (it->aside != juce::File() && it->aside.exists())
                    clean = renameOnly(it->aside, it->placed, ignored) && clean;
            }
            cleanTemporaries();
            return clean ? failure(why + " Nothing was changed.")
                         : failure(why + " Putting the old version back failed too; install again, or look in "
                                       + folder.getFullPathName() + ".",
                                   true);
        };
        for (const auto& name : bundles)
        {
            const juce::File placed = folder.getChildFile(name);
            Swapped swap{placed, {}};
            if (placed.exists())
            {
                const juce::File aside = placed.getSiblingFile(name + ".old-" + id);
                if (!allowed(target, "aside " + name))
                    return rollBack("Cannot rename " + placed.getFullPathName() + " (test).");
                if (!renameOnly(placed, aside, error))
                    return rollBack(error);
                swap.aside = aside;
            }
            if (!allowed(target, "swap " + name) || !renameOnly(temporaryOf(name), placed, error))
            {
                if (swap.aside != juce::File())
                {
                    juce::String ignored;
                    if (!renameOnly(swap.aside, placed, ignored))
                        return failure("Putting " + placed.getFullPathName() + " back failed; install again.", true);
                }
                return rollBack(error.isNotEmpty() ? error : "Cannot rename " + name + " into place (test).");
            }
            swapped.push_back(swap);
        }
        for (const auto& swap : swapped)
            if (swap.aside != juce::File() && (!allowed(target, "delete " + swap.aside.getFileName()) || !retire(swap.aside)))
                outcome.cautions.add("Could not delete the old version in " + swap.aside.getFullPathName()
                                     + "; delete it by hand.");
        meter(Step::Swapping, 0.5);

        // An install moved from another folder: the bundles there go, with the same rename-aside-and-delete. Now that
        // the new bundles exist, a "previous" one that is really one of them (the same folder by another path, through
        // a junction or link) or that holds the new folder is left alone.
        if (previous != juce::File() && !platform::sameFolder(previous, folder))
        {
            for (const auto& name : previousBundles)
            {
                const juce::File old = previous.getChildFile(name);
                const juce::File fresh = folder.getChildFile(name);
                if (!old.isDirectory() || old.isSymbolicLink() || platform::sameFolder(old, fresh) || folder.isAChildOf(old))
                    continue;
                if (!removeBundle(old, id, target, outcome, error))
                    outcome.cautions.add(error + " The old copy is still in " + previous.getFullPathName() + ".");
            }
            deleteIfEmpty(previous, product);
        }
        meter(Step::Swapping, 1.0);

        // The uninstaller and the record; an install recorded in the other scope moves into this one.
        meter(Step::Registering, 0.0, "Recording the install");
        InstallRecord installed;
        installed.version = product.version;
        installed.folder = folder;
        installed.bundles = bundles;
        installed.bytes = payload.totalBytes();
        if (target.uninstallerFolder != juce::File())
        {
            const juce::File program = target.uninstallerFolder.getChildFile(product.uninstallerFileName());
            if (program == target.uninstallerSource)
                installed.uninstaller = program;
            else if (target.uninstallerFolder.createDirectory() && copyProgram(target.uninstallerSource, program, error))
                installed.uninstaller = program;
            else
                outcome.cautions.add("Could not copy the uninstaller to " + program.getFullPathName() + ": " + error);
            if (installed.uninstaller != juce::File())
                installed.bytes += installed.uninstaller.getSize();
        }
        if (target.records && !target.records->write(installed, product, error))
            outcome.cautions.add(error + " Settings > Apps may not list this install, and a later Remove may not find it.");
        else
        {
            if (record.has_value() && record->uninstaller != installed.uninstaller
                && record->uninstaller != juce::File::getSpecialLocation(juce::File::currentExecutableFile))
                deleteUninstaller(record->uninstaller, product, target, outcome);
            if (recorded.store != nullptr && recorded.store != target.records.get() && !recorded.store->erase(error))
                outcome.cautions.add(error);
        }
        meter(Step::Registering, 1.0);

        outcome.result = Result::Done;
        outcome.message = product.pluginName + " " + product.version + " is installed in " + folder.getFullPathName() + ".";
        return outcome;
    }

    Outcome remove(const Payload& payload, const Product& product, const Target& target, const Progress& progress)
    {
        const Meter meter{progress};
        meter(Step::Checking, 0.0);
        const Recorded recorded = findRecord(target);
        const std::optional<InstallRecord>& record = recorded.record;
        const juce::File folder = record.has_value() ? record->folder : target.folder;
        if (!juce::File::isAbsolutePath(folder.getFullPathName()))
            return failure("The record names no folder. Nothing was changed.");
        if (const juce::File inside = enclosingBundle(folder); inside != juce::File())
            return failure(folder.getFullPathName() + " is inside the plug-in bundle " + inside.getFileName()
                           + "; the installer never removes from there. Nothing was changed.");
        const juce::StringArray bundles =
            record.has_value() ? trustedBundles(record->bundles, payload) : payload.bundles();

        const platform::FolderLock lock(folder);
        if (!lock.held())
            return failure("Another installer is working in " + folder.getFullPathName()
                           + ". Let it finish, then try again. Nothing was changed.");

        juce::StringArray present;
        for (const auto& name : bundles)
        {
            const juce::File bundle = folder.getChildFile(name);
            if (bundle.isSymbolicLink())
                return failure(bundle.getFullPathName()
                               + " is a link; the installer never removes or follows one. Nothing was changed.");
            if (bundle.isDirectory())
                present.add(name);
        }

        juce::Array<juce::File> files;
        collectFiles(folder, present, files);
        if (target.loadedBy)
            if (const juce::StringArray programs = target.loadedBy(files); !programs.isEmpty())
                return refusedLoaded(product, programs, true);
        meter(Step::Checking, 1.0);

        Outcome outcome;
        juce::String error;
        const juce::String id = runId();
        for (int i = 0; i < present.size(); ++i)
        {
            const juce::File bundle = folder.getChildFile(present[i]);
            if (!removeBundle(bundle, id, target, outcome, error))
                return failure(error + (i == 0 ? juce::String(" Nothing was changed.")
                                               : " " + present.joinIntoString(", ", 0, i) + " had already been removed."),
                               i > 0);
            meter(Step::Removing, static_cast<double>(i + 1) / present.size(), "Removed " + present[i]);
        }
        if (!present.isEmpty())
            deleteIfEmpty(folder, product);

        meter(Step::Registering, 0.0, "Removing the record");
        if (record.has_value() && record->uninstaller != juce::File())
        {
            const juce::File self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
            if (record->uninstaller == self)
                outcome.removedRunningUninstaller = trustedUninstaller(self, product, target);
            else
                deleteUninstaller(record->uninstaller, product, target, outcome);
        }
        if (recorded.store != nullptr && !recorded.store->erase(error))
            outcome.cautions.add(error);
        meter(Step::Registering, 1.0);

        outcome.result = Result::Done;
        outcome.message = present.isEmpty() && !record.has_value()
                              ? product.pluginName + " was not installed in " + folder.getFullPathName() + "."
                              : product.pluginName + " is removed from " + folder.getFullPathName() + ".";
        return outcome;
    }
}
