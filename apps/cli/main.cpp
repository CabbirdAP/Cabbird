#include <abc/cli/diagnostic_cli.hpp>

#include "cabbird/pipe_identity.hpp"

#include <Windows.h>

#include <string>

namespace {

constexpr char kUsageText[] =
    "cabbird-cli - one-shot client for the Cabbird runtime diagnostics pipe\n"
    "\n"
    "usage:\n"
    "  cabbird-cli --pid <pid> <command> [arguments...]\n"
    "  cabbird-cli --help\n"
    "\n"
    "output contract:\n"
    "  For --pid commands, stdout is exactly one UTF-8 JSON reply line, for example\n"
    "    {\"ok\":true,\"pid\":1234}\n"
    "    {\"ok\":false,\"error\":\"unknown command; use help\"}\n"
    "  Parse stdout as JSON and check \"ok\". Exit code 0 means a reply was received,\n"
    "  including replies where \"ok\" is false. stderr contains client-side failures only.\n"
    "  Local --help prints this text without connecting to a process.\n"
    "  Arguments are joined with single spaces. A pattern such as \"48 8B ?? 48 85 C0\"\n"
    "  may be quoted as one argument or passed as several. Line breaks are rejected.\n"
    "  The command plus its final newline must fit in 64 KiB.\n"
    "\n"
    "target:\n"
    "  --pid <pid>   PID of the process hosting the Cabbird runtime.\n"
    "                The pipe is \\\\.\\pipe\\LOCAL\\Cabbird-<pid>; [Analyzer] PipePrefix\n"
    "                must be Cabbird. Use the same Windows user/logon session as the runtime.\n"
    "                The runtime creates its pipe for an ordinary, non-elevated console.\n"
    "\n"
    "commands:\n"
    "  discovery and prepared snapshots\n"
    "    ping                        liveness: {\"ok\":true,\"pid\":<runtime pid>}\n"
    "    help                        the loaded runtime's command list as JSON\n"
    "    status                      runtime root, game id, platform flags and service health\n"
    "    plugins                     prepared plugin diagnostics from the runtime status snapshot\n"
    "    modules                     loaded module name, path, base address and image size\n"
    "    sections <module|.>         PE section base, size and characteristics\n"
    "    regions <module|.>          memory region state, protection and type\n"
    "    unity                       prepared Unity Profile snapshot; does not rescan\n"
    "    profile                     same prepared snapshot as unity\n"
    "    snapshot [filename]         write modules and the prepared Profile into the runtime root\n"
    "                                No reflection subcommands are currently wired by the host.\n"
    "\n"
    "  explicit scans (require an active Profile and a diagnostic request)\n"
    "    scan <module|.> <section> <pattern>\n"
    "                                scan one PE section; hex bytes accept ?? and nibble wildcards\n"
    "    xrefs <module|.> <target>   executable-section references to an absolute target address\n"
    "    heap-scan <ascii|utf16> <text> [limit]\n"
    "                                scan private memory for one text token; limit defaults to 256,\n"
    "                                maximum 4096; utf16 widens ASCII text to UTF-16LE\n"
    "    il2cpp-objects <namespace|-> <class> [field|-] [limit]\n"
    "                                request an IL2CPP object scan on the Game thread; default 32,\n"
    "                                maximum 256; - means empty namespace or no field\n"
    "\n"
    "  reading memory\n"
    "    read <address> <size>       size <= 1048576; returns raw hex bytes\n"
    "    chain <base> [offset ...]   follow at most 64 pointer offsets and return the end address\n"
    "    ptr <address>               read one pointer\n"
    "    rip <instruction> <disp_offset> <instruction_size>\n"
    "                                resolve a RIP-relative operand to its absolute target\n"
    "    f32 <address> [count]       float32 values; default count 3, maximum 256\n"
    "    f64 <address> [count]       float64 values; default count 3, maximum 256\n"
    "\n"
    "  writing memory (only an explicitly authorized, owned test process)\n"
    "    write <address> <hex bytes>       write into an already writable page\n"
    "    patch <address> <hex bytes>       change protection, write, flush cache, restore protection\n"
    "    protect <address> <size> <r|rw|x|rx|rwx>\n"
    "    alloc <size> [protection]         allocate at most 268435456 bytes; default rw\n"
    "    free <address>                    release an address returned by alloc\n"
    "    Hex bytes are space separated, e.g. \"90 90\". write/patch return the previous bytes;\n"
    "    protect returns the previous page protection; alloc returns the allocation address.\n"
    "\n"
    "arguments:\n"
    "  <module>      . is the main executable; use GameAssembly.dll for the IL2CPP native module\n"
    "  <address>     0x-prefixed hex or decimal; sizes and offsets use the same parser\n"
    "  <section>     PE section name, e.g. .text\n"
    "  <pattern>     hex bytes: ?? matches one byte, 4? fixes the high nibble, ?F the low nibble\n"
    "  protection    r, rw, x, rx, rwx, or a numeric PAGE_* value\n"
    "  <text>        one token without whitespace; this grammar does not preserve quoted spaces\n"
    "\n"
    "exit codes:\n"
    "  0   a reply was received; inspect its JSON \"ok\" field (also returned by local --help)\n"
    "  2   invalid usage, malformed --pid, unencodable argument, line break or oversized request\n"
    "  3   connection failed: 2 = no pipe, 5 = access denied, 231 = all instances busy\n"
    "  4   pipe configuration or request write failed\n"
    "  5   response read, empty response or stdout write failed\n"
    "\n"
    "typical read-only discovery:\n"
    "  cabbird-cli --pid 1234 ping\n"
    "  cabbird-cli --pid 1234 status\n"
    "  cabbird-cli --pid 1234 plugins\n"
    "  cabbird-cli --pid 1234 modules\n"
    "  cabbird-cli --pid 1234 profile\n";

std::wstring TargetImagePath(DWORD process_id, DWORD& error) {
    error = ERROR_SUCCESS;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) {
        error = GetLastError();
        return {};
    }
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const BOOL queried = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    if (queried == FALSE) error = GetLastError();
    CloseHandle(process);
    if (queried == FALSE) return {};
    path.resize(size);
    return path;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    abc::cli::DiagnosticCliSpec spec;
    spec.tool_name = "cabbird-cli";
    spec.brand_name = "Cabbird";
    spec.include_ue_commands = false;
    spec.usage_override = kUsageText;
    spec.resolve_pipe_name = [](DWORD pid, DWORD& error) -> std::wstring {
        const std::wstring target_image = TargetImagePath(pid, error);
        if (error == ERROR_ACCESS_DENIED) return {};
        error = ERROR_SUCCESS;
        return cabbird::BuildDerivedPipeName(target_image, pid);
    };
    return abc::cli::RunDiagnosticCli(argc, argv, spec);
}
