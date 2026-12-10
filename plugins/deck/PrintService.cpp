#include "PrintService.h"

#include "spool_core/TruePeak.h"
#include "spool_core/Units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace spool::deck
{
    namespace
    {
        // Frames decoded and resampled at a time: about a millisecond of work, so a cancel or the destructor is
        // answered within milliseconds.
        constexpr int kPieceFrames = 65536;
        constexpr std::uint32_t kMaxSampleRate = 768000;

        // WAV, AIFF, FLAC and MP3 (6.8.2), and nothing else.
        void registerFormats(juce::AudioFormatManager& formats)
        {
            formats.registerFormat(new juce::WavAudioFormat(), true);
            formats.registerFormat(new juce::AiffAudioFormat(), false);
            formats.registerFormat(new juce::FlacAudioFormat(), false);
            formats.registerFormat(new juce::MP3AudioFormat(), false);
        }

        std::filesystem::path toPath(const juce::File& file)
        {
            return std::filesystem::path(file.getFullPathName().toWideCharPointer());
        }

        juce::File toFile(const std::filesystem::path& path)
        {
            return juce::File(juce::String(path.wstring().c_str()));
        }

        print::LocalTime localTimeNow()
        {
            const auto now = juce::Time::getCurrentTime();
            return {now.getYear(), now.getMonth() + 1, now.getDayOfMonth(), now.getHours(), now.getMinutes()};
        }

        juce::String tenthsText(int tenths)
        {
            return juce::String(tenths / 10) + "." + juce::String(tenths % 10);
        }

        juce::String dbfsText(double linear)
        {
            if (!(linear > 0.0))
                return "-inf dBFS";
            const double db = 20.0 * std::log10(linear);
            return (db > 0.0 ? "+" : "") + juce::String(db, 1) + " dBFS";
        }

        bool isMp3(const juce::File& file)
        {
            return file.hasFileExtension("mp3");
        }

        // Reads a whole source through a resampler into a sink, a piece at a time.
        enum class StreamOutcome
        {
            Done,
            Cancelled,
            OpenError,
            Changed,
            ReadError,
            WriteError,
        };

        juce::String describe(StreamOutcome outcome)
        {
            switch (outcome)
            {
            case StreamOutcome::OpenError: return "the file could not be opened again";
            case StreamOutcome::Changed: return "the file has changed since it was loaded: load it again";
            case StreamOutcome::ReadError: return "the file could not be decoded";
            default: return {};
            }
        }
    }

    PrintService::PrintService(Config config) : settings_(std::move(config.settingsFile), std::move(config.settingsMutexName))
    {
    }

    PrintService::~PrintService()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            queue_.clear();
            keepPartial_ = true;
            cancel_ = true;
        }
        changed_.notify_all();
        if (thread_.joinable())
            thread_.join();
    }

    // ---- the queue and the print thread ----

    void PrintService::enqueue(Job job)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_)
                return;
            queue_.push_back(std::move(job));
            if (!thread_.joinable())
                thread_ = std::thread([this] { threadMain(); });
        }
        changed_.notify_all();
    }

    void PrintService::threadMain()
    {
        juce::Thread::setCurrentThreadName("Spool print");
        juce::AudioFormatManager formats;
        registerFormats(formats);

        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                running_ = false;
                changed_.notify_all();
                changed_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_)
                    return;
                job = std::move(queue_.front());
                queue_.pop_front();
                running_ = true;
                runningPrint_ = job.kind == Job::Kind::Print;
                cancel_ = false;
            }

            try
            {
                switch (job.kind)
                {
                case Job::Kind::Load:
                    runLoad(job, formats);
                    break;
                case Job::Kind::Print:
                    runPrint(job, formats);
                    break;
                case Job::Kind::WriteResult:
                    writeResult(job.file);
                    break;
                }
            }
            catch (const std::exception& e)
            {
                failUnfinished(job, juce::String("unexpected error: ") + e.what());
            }
            catch (...)
            {
                failUnfinished(job, "unexpected error");
            }

            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (job.kind == Job::Kind::Print)
                {
                    printing_ = false;
                    progress_ = {};
                }
                runningPrint_ = false;
            }
            touch();
        }
    }

    void PrintService::failUnfinished(const Job& job, const juce::String& message)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (job.kind == Job::Kind::Load && source_.file == job.file && source_.state == SourceInfo::State::Loading)
        {
            source_.state = SourceInfo::State::Failed;
            source_.message = message;
        }
        if (job.kind == Job::Kind::Print)
            for (const int index : job.jobIndices)
            {
                auto& r = results_[static_cast<std::size_t>(index)];
                if (r.status == PrintResult::Status::Queued || r.status == PrintResult::Status::Running)
                {
                    r.status = PrintResult::Status::Failed;
                    r.message = message;
                }
            }
    }

    bool PrintService::busy() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return running_ || !queue_.empty();
    }

    bool PrintService::waitUntilIdle(int timeoutMs) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return !running_ && queue_.empty(); });
    }

    void PrintService::cancel()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (auto it = queue_.begin(); it != queue_.end();)
            {
                if (it->kind == Job::Kind::Print)
                {
                    for (const int index : it->jobIndices)
                        results_[static_cast<std::size_t>(index)].status = PrintResult::Status::Cancelled;
                    it = queue_.erase(it);
                    printing_ = false;
                }
                else
                {
                    ++it;
                }
            }
            if (runningPrint_)
                cancel_ = true;
        }
        touch();
    }

    PrintService::Progress PrintService::progress() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return progress_;
    }

    std::vector<PrintService::PrintResult> PrintService::results() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return results_;
    }

    void PrintService::setResult(int index, const PrintResult& result)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            results_[static_cast<std::size_t>(index)] = result;
        }
        touch();
    }

    // ---- the source ----

    void PrintService::loadSource(const juce::File& file)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            source_ = {};
            source_.state = SourceInfo::State::Loading;
            source_.file = file;
        }
        touch();
        Job job;
        job.kind = Job::Kind::Load;
        job.file = file;
        enqueue(std::move(job));
    }

    PrintService::SourceInfo PrintService::source() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return source_;
    }

    void PrintService::runLoad(const Job& job, juce::AudioFormatManager& formats)
    {
        {
            // A later loadSource() replaced this one: nothing to do.
            const std::lock_guard<std::mutex> lock(mutex_);
            if (source_.file != job.file || source_.state != SourceInfo::State::Loading)
                return;
        }

        SourceInfo info;
        info.file = job.file;
        info.state = SourceInfo::State::Failed;

        const std::unique_ptr<juce::AudioFormatReader> reader(job.file.existsAsFile() ? formats.createReaderFor(job.file) : nullptr);
        if (!job.file.existsAsFile())
            info.message = "the file does not exist";
        else if (reader == nullptr)
            info.message = "not a WAV, AIFF, FLAC or MP3 file that can be read";
        else
        {
            info.formatName = reader->getFormatName();
            info.channels = static_cast<int>(reader->numChannels);
            info.bitsPerSample = static_cast<int>(reader->bitsPerSample);
            info.frames = reader->lengthInSamples;
            const double rate = reader->sampleRate;
            const double whole = std::round(rate);
            if (info.channels != 1 && info.channels != 2)
                info.message = "prints are mono or stereo: this file has " + juce::String(info.channels) + " channels";
            else if (!(whole >= 1.0 && whole <= kMaxSampleRate) || std::abs(rate - whole) > 1e-6)
                info.message = "unsupported sample rate: " + juce::String(rate) + " Hz";
            else if (info.frames <= 0)
                info.message = "the file has no audio";
            else
            {
                info.sampleRate = static_cast<std::uint32_t>(whole);

                // One pass for the panel's peaks.
                TruePeakMeter meter(info.channels);
                std::vector<float> buffers[2];
                for (int c = 0; c < info.channels; ++c)
                    buffers[c].resize(kPieceFrames);
                float* channels[2] = {buffers[0].data(), info.channels == 2 ? buffers[1].data() : nullptr};
                bool decoded = true;
                for (std::int64_t at = 0; at < info.frames && decoded; at += kPieceFrames)
                {
                    if (cancel_.load())
                    {
                        decoded = false;
                        info.message = "loading stopped";
                        break;
                    }
                    const int count = static_cast<int>(std::min<std::int64_t>(kPieceFrames, info.frames - at));
                    if (!reader->read(channels, info.channels, at, count))
                    {
                        decoded = false;
                        info.message = "the file could not be decoded at frame " + juce::String(at);
                        break;
                    }
                    const float* in[2] = {buffers[0].data(), info.channels == 2 ? buffers[1].data() : buffers[0].data()};
                    meter.process(in, count);
                }
                if (decoded)
                {
                    meter.finish();
                    info.samplePeak = meter.samplePeak();
                    info.truePeak = meter.truePeak();
                    info.state = SourceInfo::State::Ready;
                }
            }
        }

        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (source_.file == job.file && source_.state == SourceInfo::State::Loading)
                source_ = info;
        }
        touch();
    }

    // ---- the format question ----

    std::optional<PrintService::FormatChoice> PrintService::formatChoice() const
    {
        const juce::var settings = settings_.read();
        const juce::String format = settings.getProperty(kFormatKey, {}).toString();
        if (format == "float32")
            return FormatChoice{print::SampleFormat::Float32, print::OversRule::Float};
        if (format == "int24")
        {
            const juce::String overs = settings.getProperty(kOversKey, {}).toString();
            if (overs == "trim")
                return FormatChoice{print::SampleFormat::Int24, print::OversRule::Trim};
            if (overs == "float")
                return FormatChoice{print::SampleFormat::Int24, print::OversRule::Float};
        }
        return std::nullopt;
    }

    bool PrintService::setFormatChoice(FormatChoice choice)
    {
        return settings_.update([choice](juce::DynamicObject& object) {
            if (choice.format == print::SampleFormat::Float32)
            {
                object.setProperty(kFormatKey, "float32");
            }
            else
            {
                object.setProperty(kFormatKey, "int24");
                object.setProperty(kOversKey, choice.overs == print::OversRule::Trim ? "trim" : "float");
            }
        });
    }

    juce::File PrintService::defaultPrintFolder() const
    {
        const juce::String configured = settings_.get(kPrintFolderKey).toString();
        if (configured.isNotEmpty() && juce::File::isAbsolutePath(configured))
            return juce::File(configured);
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Spool").getChildFile("Prints");
    }

    juce::File PrintService::folderFor(const PrintRequest& request) const
    {
        if (request.besideSource)
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            return source_.file.getParentDirectory();
        }
        const juce::File root = request.folder == juce::File() ? defaultPrintFolder() : request.folder;
        return root.getChildFile(juce::String::fromUTF8(print::safeName(request.project.toStdString()).c_str()));
    }

    // ---- printing ----

    PrintService::StartResult PrintService::print(const PrintRequest& request)
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (printing_)
                return {StartStatus::Busy, "a print is running"};
            if (source_.state == SourceInfo::State::None)
                return {StartStatus::NoSource, "drop a file here, or press Browse"};
            if (source_.state == SourceInfo::State::Failed)
                return {StartStatus::SourceFailed, "the file could not be read: " + source_.message};
        }
        const auto choice = formatChoice();
        if (!choice)
            return {StartStatus::NeedsFormatChoice, kFormatQuestion};
        return startPrint(request, *choice);
    }

    PrintService::StartResult PrintService::startPrint(const PrintRequest& request, FormatChoice choice)
    {
        Job job;
        job.kind = Job::Kind::Print;
        job.request = request;
        job.choice = choice;
        job.time = localTimeNow();
        job.folder = folderFor(request);

        StartResult start;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (printing_)
                return {StartStatus::Busy, "a print is running"};
            job.file = source_.file;
            results_.clear();
            for (const double cents : request.speedsCents)
            {
                PrintResult r;
                r.cents = cents;
                r.ratio = units::ratioFromCents(cents);
                switch (print::checkRate(r.ratio))
                {
                case print::RateCheck::Ok:
                    r.status = PrintResult::Status::Queued;
                    job.jobIndices.push_back(static_cast<int>(results_.size()));
                    ++start.queued;
                    break;
                case print::RateCheck::Unity:
                    // 6.8.2 step 3 [rev-pu PU24].
                    r.status = PrintResult::Status::Refused;
                    r.message = "nothing to print at 1.00x";
                    ++start.refused;
                    break;
                case print::RateCheck::OutOfRange:
                    r.status = PrintResult::Status::Refused;
                    r.message = "out of range: prints take -2400 to +2400 c";
                    ++start.refused;
                    break;
                }
                results_.push_back(r);
            }
            if (start.queued == 0)
            {
                start.status = StartStatus::NothingToPrint;
                start.message = results_.empty() ? juce::String("no speed to print") : results_.front().message;
            }
            else
            {
                printing_ = true;
            }
        }
        touch();
        if (start.queued > 0)
            enqueue(std::move(job));
        return start;
    }

    void PrintService::runPrint(const Job& job, juce::AudioFormatManager& formats)
    {
        SourceInfo source;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            source = source_;
        }
        juce::String problem;
        if (source.file != job.file)
            problem = "another file was loaded before the print started";
        else if (source.state == SourceInfo::State::Failed)
            problem = "the file could not be read: " + source.message;
        else if (source.state != SourceInfo::State::Ready)
            problem = "the file is not loaded";
        else if (!job.folder.isDirectory() && !job.folder.createDirectory().wasOk())
            problem = "could not create the folder " + job.folder.getFullPathName();
        if (problem.isNotEmpty())
        {
            failUnfinished(job, problem);
            return;
        }

        for (const int index : job.jobIndices)
        {
            if (cancel_.load())
            {
                PrintResult r = results()[static_cast<std::size_t>(index)];
                r.status = PrintResult::Status::Cancelled;
                setResult(index, r);
                continue;
            }
            runOne(job, index, source, formats);
        }
    }

    void PrintService::runOne(const Job& job, int index, const SourceInfo& source, juce::AudioFormatManager& formats)
    {
        PrintResult r = results()[static_cast<std::size_t>(index)];
        r.status = PrintResult::Status::Running;
        r.sampleRate = source.sampleRate;
        r.sourceTruePeak = source.truePeak;
        r.sourceSamplePeak = source.samplePeak;
        setResult(index, r);

        auto fail = [&](const juce::String& message) {
            r.status = PrintResult::Status::Failed;
            r.message = message;
            setResult(index, r);
        };

        const int channels = source.channels;
        const std::int64_t frames = source.frames;
        std::vector<float> buffers[2];
        for (int c = 0; c < channels; ++c)
            buffers[c].resize(kPieceFrames);
        float* readInto[2] = {buffers[0].data(), channels == 2 ? buffers[1].data() : nullptr};
        const float* pushFrom[2] = {buffers[0].data(), channels == 2 ? buffers[1].data() : buffers[0].data()};

        // The source, decoded again from its start by a fresh reader (so the dry run and the print decode the same
        // samples, whatever a format's seeking does), through a resampler into a sink.
        auto stream = [&](print::Resampler& resampler, print::FrameSink& sink, bool dryRun) {
            const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(job.file));
            if (reader == nullptr)
                return StreamOutcome::OpenError;
            if (static_cast<int>(reader->numChannels) != source.channels || reader->lengthInSamples != source.frames
                || std::round(reader->sampleRate) != static_cast<double>(source.sampleRate))
                return StreamOutcome::Changed;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                progress_ = {index, 0, frames, dryRun};
            }
            for (std::int64_t at = 0; at < frames; at += kPieceFrames)
            {
                if (cancel_.load())
                    return StreamOutcome::Cancelled;
                const int count = static_cast<int>(std::min<std::int64_t>(kPieceFrames, frames - at));
                if (!reader->read(readInto, channels, at, count))
                    return StreamOutcome::ReadError;
                if (!resampler.push(pushFrom, count, sink))
                    return StreamOutcome::WriteError;
                {
                    const std::lock_guard<std::mutex> lock(mutex_);
                    progress_.done = at + count;
                }
                touch();
            }
            return resampler.finish(sink) ? StreamOutcome::Done : StreamOutcome::WriteError;
        };

        // 24-bit: a dry run finds the print's exact extremes, and the remembered rule decides (6.8.5).
        print::Int24Decision decision;
        decision.format = job.choice.format;
        if (job.choice.format == print::SampleFormat::Int24)
        {
            print::Resampler dry(r.ratio, channels);
            print::NullSink nothing;
            const StreamOutcome outcome = stream(dry, nothing, true);
            if (outcome == StreamOutcome::Cancelled)
            {
                r.status = PrintResult::Status::Cancelled;
                return setResult(index, r);
            }
            if (outcome != StreamOutcome::Done)
                return fail(describe(outcome));
            decision = print::decideInt24(dry.maxSample(), dry.minSample(), job.choice.overs);
        }

        const std::int64_t outputFrames = print::outputFrames(frames, r.ratio);
        if (!print::fitsInWav(outputFrames, decision.format, channels))
            return fail("the print would be longer than a WAV file can hold (4 GiB)");

        print::NameFields fields;
        fields.project = job.request.project.toStdString();
        fields.time = job.time;
        fields.speedCents = r.cents;
        fields.sourceBpm = job.request.sourceBpm;
        fields.sourceKey = job.request.sourceKey;
        fields.tuningCents = job.request.tuningCents;
        fields.trimTenthsDb = decision.format == print::SampleFormat::Int24 ? decision.trimTenthsDb : 0;
        const std::string stem = print::fileStem(fields);

        print::PrintFile file;
        if (!file.open(toPath(job.folder), stem, {source.sampleRate, channels, decision.format, decision.gain}))
            return fail(juce::String::fromUTF8(file.error().c_str()));

        print::Resampler resampler(r.ratio, channels);
        const StreamOutcome outcome = stream(resampler, file, false);
        if (outcome == StreamOutcome::Cancelled)
        {
            // Destroyed mid-print: the partial stays, as after a crash. Cancelled by the user: deleted.
            if (keepPartial_.load())
            {
                file.abandon();
                r.file = toFile(file.partialPath());
            }
            else
            {
                file.discard();
            }
            r.status = PrintResult::Status::Cancelled;
            return setResult(index, r);
        }
        if (outcome != StreamOutcome::Done)
        {
            const juce::String why = outcome == StreamOutcome::WriteError ? juce::String::fromUTF8(file.error().c_str())
                                                                           : describe(outcome);
            file.discard();
            return fail(why);
        }
        if (!file.finish())
            return fail(juce::String::fromUTF8(file.error().c_str()));

        r.status = PrintResult::Status::Done;
        r.file = toFile(file.finalPath());
        r.frames = file.framesWritten();
        r.format = decision.format;
        r.untrimmedPeak = resampler.peak();
        r.peak = decision.format == print::SampleFormat::Int24 ? resampler.peak() * decision.gain : resampler.peak();
        r.trimTenthsDb = fields.trimTenthsDb;
        r.clipDb = decision.clipDb;
        r.note = noteFor(decision, job.choice.format == print::SampleFormat::Int24, r.peak);
        if (isMp3(job.file))
            r.note = (r.note.isEmpty() ? juce::String() : r.note + "; ")
                   + "MP3 decoded as it is: the encoder's padding at the start is in the print";
        if (file.clippedSamples() > 0)
            r.note = (r.note.isEmpty() ? juce::String() : r.note + "; ") + juce::String((juce::int64) file.clippedSamples())
                   + " samples did not fit 24 bits";
        setResult(index, r);
    }

    juce::String PrintService::noteFor(const print::Int24Decision& decision, bool askedForInt24, double peak)
    {
        if (askedForInt24 && decision.wouldClip())
        {
            const juce::String clip = "24-bit would clip by " + tenthsText(decision.clipTenthsDb()) + " dB";
            if (decision.format == print::SampleFormat::Int24)
                return clip + ": trimmed by " + tenthsText(decision.trimTenthsDb) + " dB, stated in the file name";
            return clip + ": written as 32-bit float";
        }
        if (!askedForInt24 && peak > 1.0)
            return "peak " + dbfsText(peak) + ": 32-bit float keeps the overs";
        return {};
    }

    // ---- folders ----

    std::vector<print::PartialPrint> PrintService::partialPrints(const juce::File& folder)
    {
        return print::findPartials(toPath(folder));
    }

    std::uint64_t PrintService::folderBytes(const juce::File& folder)
    {
        std::uint64_t total = 0;
        for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*", juce::File::findFiles))
            total += static_cast<std::uint64_t>(entry.getFileSize());
        return total;
    }

    // ---- the fake host's hook ----

   #if SPOOL_TEST_FEATURES
    bool PrintService::startTestRequestFromEnvironment()
    {
        const juce::String path = juce::SystemStats::getEnvironmentVariable(kTestRequestVariable, {});
        if (!juce::File::isAbsolutePath(path))
            return false;
        return startTestRequest(juce::File(path));
    }

    bool PrintService::startTestRequest(const juce::File& requestFile)
    {
        if (testRequestStarted_)
            return false;
        testRequestStarted_ = true;
        // juce::File asserts on a relative path; a request with one is simply not run.
        auto absolute = [](const juce::String& path) {
            return juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
        };
        juce::StringPairArray fields;
        for (const auto& line : juce::StringArray::fromLines(requestFile.loadFileAsString()))
        {
            const int equals = line.indexOfChar('=');
            if (equals > 0)
                fields.set(line.substring(0, equals).trim(), line.substring(equals + 1).trim());
        }

        PrintRequest request;
        for (const auto& speed : juce::StringArray::fromTokens(fields["speeds"], ",", {}))
            if (speed.trim().isNotEmpty())
                request.speedsCents.push_back(speed.trim().getDoubleValue());
        request.project = fields["project"];
        request.folder = absolute(fields["folder"]);
        request.sourceBpm = fields["sourceBpm"].getDoubleValue();
        request.sourceKey = keys::parseKey(fields["key"].toStdString());
        request.tuningCents = fields["tuning"].getDoubleValue();

        FormatChoice choice;
        choice.format = fields["format"] == "int24" ? print::SampleFormat::Int24 : print::SampleFormat::Float32;
        choice.overs = fields["overs"] == "float" ? print::OversRule::Float : print::OversRule::Trim;

        const juce::File source = absolute(fields["source"]);
        const juce::File result = absolute(fields["result"]);
        if (source == juce::File() || result == juce::File() || request.folder == juce::File())
            return false;

        loadSource(source);
        const StartResult start = startPrint(request, choice);
        juce::ignoreUnused(start);  // refusals and failures go to the result file
        Job write;
        write.kind = Job::Kind::WriteResult;
        write.file = result;
        enqueue(std::move(write));
        return true;
    }
   #endif

    void PrintService::writeResult(const juce::File& file) const
    {
        auto statusText = [](PrintResult::Status s) {
            switch (s)
            {
            case PrintResult::Status::Queued: return "queued";
            case PrintResult::Status::Running: return "running";
            case PrintResult::Status::Done: return "done";
            case PrintResult::Status::Refused: return "refused";
            case PrintResult::Status::Failed: return "failed";
            case PrintResult::Status::Cancelled: return "cancelled";
            }
            return "unknown";
        };
        auto number = [](double v) { return juce::String(v, 9); };

        const SourceInfo src = source();
        juce::String text = "spool-print-result 1\n";
        text << "source\tstate=" << (src.state == SourceInfo::State::Ready ? "ready" : "failed") << "\tframes=" << juce::String(src.frames)
             << "\trate=" << juce::String((int) src.sampleRate) << "\tchannels=" << juce::String(src.channels)
             << "\tsamplePeak=" << number(src.samplePeak) << "\ttruePeak=" << number(src.truePeak) << "\tmessage=" << src.message << "\n";
        const auto all = results();
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            const auto& r = all[i];
            text << "job\tindex=" << juce::String((int) i) << "\tstatus=" << statusText(r.status) << "\tcents=" << number(r.cents)
                 << "\tratio=" << number(r.ratio) << "\tframes=" << juce::String(r.frames) << "\trate=" << juce::String((int) r.sampleRate)
                 << "\tformat=" << (r.format == print::SampleFormat::Int24 ? "int24" : "float32") << "\tpeak=" << number(r.peak)
                 << "\tuntrimmedPeak=" << number(r.untrimmedPeak) << "\tsourceTruePeak=" << number(r.sourceTruePeak)
                 << "\tsourceSamplePeak=" << number(r.sourceSamplePeak) << "\ttrimTenthsDb=" << juce::String(r.trimTenthsDb)
                 << "\tclipDb=" << number(r.clipDb) << "\tfile=" << r.file.getFullPathName() << "\tnote=" << r.note
                 << "\tmessage=" << r.message << "\n";
        }
        text << "end\tjobs=" << juce::String((int) all.size()) << "\n";

        // Written beside the result and moved over it, so a reader never sees half of it.
        const juce::File temporary = file.getSiblingFile(file.getFileName() + ".tmp");
        if (temporary.replaceWithText(text, false, false, "\n"))
            temporary.moveFileTo(file);
    }
}
