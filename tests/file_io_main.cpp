int file_io_main(int argc, char **argv);

#ifdef _WIN32
#include "ps2/os.hpp"
#include <vector>

// Match the runtime's UTF-8 path contract independently of the ANSI code page.
int wmain(int argc, wchar_t **argv) {
    std::vector<std::string> strings(argc);
    std::vector<char *> args(argc + 1);
    for (int i = 0; i < argc; ++i) {
        strings[i] = ps2::os::utf8(argv[i]);
        args[i] = strings[i].data();
    }
    return file_io_main(argc, args.data());
}
#else
int main(int argc, char **argv) { return file_io_main(argc, argv); }
#endif