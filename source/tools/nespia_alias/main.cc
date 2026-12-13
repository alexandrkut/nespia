//
// Aspia Project
// Copyright (C) 2016-2026 Dmitry Chapyshev <dmitry@aspia.ru>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

// The nespia_ alias of a program.
//
// The programs keep their aspia_ names: the ImagePath of a service, the target of
// CloseApplication, the FileKey of a custom action of the installer and the deploy scripts all
// point at aspia_client, aspia_host, aspia_router and aspia_relay, and none of that changes here.
// This file builds four small programs that carry the nespia_ name for people and for new scripts:
// each of them starts the aspia_ program that sits in the same directory, waits for it and returns
// its exit code, so from the outside the alias is the program.
//
// The alias finds its target by its own file name - the nespia_ prefix becomes aspia_ - so nothing
// is baked in and one source builds all four.

#include <windows.h>

#include <string>
#include <vector>

namespace {

// The prefix of the alias and the prefix of the program it starts.
const wchar_t kAliasPrefix[] = L"nespia_";
const wchar_t kProgramPrefix[] = L"aspia_";

// What the alias returns when the program next to it is not there. The codes of the program
// itself are passed through untouched, so 2 is the only code of the alias.
const int kProgramMissing = 2;

//--------------------------------------------------------------------------------------------------
// The path of this module, without the length limit a fixed buffer would put on a long path.
bool modulePath(std::wstring* path)
{
    std::wstring buffer(512, L'\0');

    for (;;)
    {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));

        if (length == 0)
            return false;

        // A buffer that was filled to the brim holds a truncated path, so it is grown and asked
        // again. On success the length does not count the terminating null.
        if (length < buffer.size())
        {
            buffer.resize(length);
            *path = std::move(buffer);
            return true;
        }

        buffer.resize(buffer.size() * 2);
    }
}

//--------------------------------------------------------------------------------------------------
// The part of the command line of this process that follows its own first argument. Taking it from
// the raw line instead of from the parsed arguments keeps the quoting of a path with spaces in it
// exactly as the caller wrote it.
std::wstring argumentsOfCommandLine()
{
    const std::wstring command_line = GetCommandLineW();
    size_t position = 0;

    if (!command_line.empty() && command_line[0] == L'"')
    {
        // A first argument in quotes ends at the next quote, spaces inside it being part of it.
        position = command_line.find(L'"', 1);
        position = (position == std::wstring::npos) ? command_line.size() : position + 1;
    }
    else
    {
        position = command_line.find_first_of(L" \t");
        position = (position == std::wstring::npos) ? command_line.size() : position;
    }

    return command_line.substr(position);
}

//--------------------------------------------------------------------------------------------------
// The text of an error, written where the caller can see it: stderr for a console alias, and a
// message box for one without a console, which is what a double click starts.
void reportError(const std::wstring& text)
{
    const std::string message = [&text]()
    {
        const int size = WideCharToMultiByte(
            CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);

        if (size <= 0)
            return std::string();

        std::string result(static_cast<size_t>(size), '\0');
        WideCharToMultiByte(CP_ACP, 0, text.data(), static_cast<int>(text.size()), result.data(),
                            size, nullptr, nullptr);
        return result;
    }();

    const HANDLE error_handle = GetStdHandle(STD_ERROR_HANDLE);

    if (error_handle != nullptr && error_handle != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        WriteFile(error_handle, message.data(), static_cast<DWORD>(message.size()), &written,
                  nullptr);
    }

#ifdef NESPIA_SHIM_GUI
    MessageBoxW(nullptr, text.c_str(), L"Nespia", MB_OK | MB_ICONERROR);
#endif
}

//--------------------------------------------------------------------------------------------------
int fail(const std::wstring& text)
{
    reportError(text + L"\r\n");
    return kProgramMissing;
}

//--------------------------------------------------------------------------------------------------
int run()
{
    std::wstring self;

    if (!modulePath(&self))
        return fail(L"Unable to read the path of this program.");

    const size_t slash = self.find_last_of(L"\\/");

    if (slash == std::wstring::npos)
        return fail(L"Unable to find the directory of this program.");

    const std::wstring directory = self.substr(0, slash);
    const std::wstring file_name = self.substr(slash + 1);
    const std::wstring alias_prefix(kAliasPrefix);

    if (file_name.size() <= alias_prefix.size() ||
        file_name.compare(0, alias_prefix.size(), alias_prefix) != 0)
    {
        return fail(file_name + L" is not a nespia_ alias.");
    }

    const std::wstring program_name =
        std::wstring(kProgramPrefix) + file_name.substr(alias_prefix.size());
    const std::wstring program = directory + L"\\" + program_name;

    // A name that maps onto itself would start itself, and the child would do it again for as long
    // as the machine lasts. Nothing can produce it today, and the check costs one comparison.
    if (program == self)
        return fail(file_name + L" names no program to start.");

    const DWORD attributes = GetFileAttributesW(program.c_str());

    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return fail(program + L" was not found.");

    // The program is named first, so its own first argument is its path and not the path of the
    // alias: everything that reads argv[0] - the usage of --help above all - reads the program.
    std::wstring command_line = L"\"" + program + L"\"" + argumentsOfCommandLine();

    std::vector<wchar_t> mutable_command_line(command_line.begin(), command_line.end());
    mutable_command_line.push_back(L'\0');

    STARTUPINFOW startup_info = {};
    startup_info.cb = sizeof(startup_info);

    // The standard handles of the alias are handed over as they are, so what the program writes
    // lands in the file or the pipe the alias was started with.
    startup_info.dwFlags = STARTF_USESTDHANDLES;
    startup_info.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup_info.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup_info.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION process_info = {};

    // The working directory stays the one of the caller: starting the program directly would give
    // it that directory, and the alias must not change what a path in the arguments means.
    if (!CreateProcessW(program.c_str(), mutable_command_line.data(), nullptr, nullptr, TRUE, 0,
                        nullptr, nullptr, &startup_info, &process_info))
    {
        return fail(program + L" could not be started (error " +
                    std::to_wstring(GetLastError()) + L").");
    }

    CloseHandle(process_info.hThread);

    WaitForSingleObject(process_info.hProcess, INFINITE);

    DWORD exit_code = 1;
    GetExitCodeProcess(process_info.hProcess, &exit_code);
    CloseHandle(process_info.hProcess);

    return static_cast<int>(exit_code);
}

} // namespace

#ifdef NESPIA_SHIM_GUI
// A program without a console: WinMain is the entry point the WINDOWS subsystem asks for, and no
// console window appears when the alias is double-clicked.
int WINAPI WinMain(HINSTANCE /* instance */,
                   HINSTANCE /* previous_instance */,
                   LPSTR /* command_line */,
                   int /* show_command */)
{
    return run();
}
#else
// A console program: the console belongs to whoever started the alias, and the stream is the one
// the program writes into.
int main()
{
    return run();
}
#endif
