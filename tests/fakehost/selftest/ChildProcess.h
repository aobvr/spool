#pragma once

// The self-tests' children off Windows (host_test.cpp, program_test.cpp): this program run again with other
// arguments, as the Windows tests do with CreateProcessW. The child gets this process's environment as it is at the
// call (so a test sets a variable first, as the Windows tests do), its standard output and error go to a file, it may
// start in another folder, and it is killed if it runs past the limit.

#if !defined(_WIN32)

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace spool::fakehost::selftest
{
    struct ChildRun
    {
        bool finished = false;
        int exitCode = -1;   // the child's exit status, or 128 + the signal that ended it
        std::string output;  // its standard output and error
    };

    inline std::string thisProgram()
    {
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size) != 0)
            return {};
        path.resize(std::strlen(path.c_str()));
        return path;
    }

    inline ChildRun runThisProgram(const std::vector<std::string>& arguments, const std::filesystem::path& log,
                                   const std::filesystem::path& folder = {},
                                   std::chrono::seconds limit = std::chrono::seconds(60))
    {
        ChildRun result;
        const std::string program = thisProgram();
        std::vector<std::string> argumentCopies;
        argumentCopies.push_back(program);
        argumentCopies.insert(argumentCopies.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        for (auto& a : argumentCopies)
            argv.push_back(a.data());
        argv.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        const std::string logPath = log.string();
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        const std::string folderPath = folder.string();
        if (!folder.empty())
            posix_spawn_file_actions_addchdir_np(&actions, folderPath.c_str());
        pid_t child = -1;
        const int spawned = posix_spawn(&child, program.c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        if (spawned != 0)
            return result;

        int status = 0;
        const auto until = std::chrono::steady_clock::now() + limit;
        for (;;)
        {
            const pid_t done = waitpid(child, &status, WNOHANG);
            if (done == child)
            {
                result.finished = true;
                break;
            }
            if (std::chrono::steady_clock::now() >= until)
            {
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (WIFEXITED(status))
            result.exitCode = WEXITSTATUS(status);
        else if (WIFSIGNALED(status))
            result.exitCode = 128 + WTERMSIG(status);

        std::ifstream in(log, std::ios::binary);
        result.output.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return result;
    }
}

#endif
