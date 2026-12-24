#include "../source/home_install.hpp"
#include <filesystem>
#include <cassert>
#include <fstream>
namespace fs = std::filesystem;
int main() {
    char root[] = "/tmp/home-test-XXXXXX";
    auto old = fs::current_path();
    assert(mkdtemp(root));
    fs::current_path(root);
    std::string error;
    using namespace home;
    assert(!change(true, error));
    fs::create_directories("sdmc:/atmosphere");
    fs::create_directories(source);
    for (auto file : files) std::ofstream(path(source, file)) << file;
    fs::create_directories(live);
    std::ofstream(path(live, "exefs.nsp")) << "foreign";
    assert(!change(true, error) && !change(false, error));
    assert(fs::file_size(path(live, "exefs.nsp")) == 7);
    fs::rename(live, "original");
    fs::remove(path(source, files[1]));
    assert(!change(true, error) && absent(live) && absent(stage));
    std::ofstream(path(source, files[1])) << files[1];
    fs::create_directory(stage);
    assert(!change(true, error) && absent(live));
    fs::remove(stage);
    assert(change(true, error) && ours(live));
    assert(!change(true, error));
    std::ofstream(path(live,"extra")) << "user";
    assert(!change(false, error));
    fs::remove(path(live,"extra"));
    std::ofstream(path(live,files[0])) << "invalid";
    assert(!change(false, error));
    std::ofstream(path(live,files[0])) << files[0];
    assert(change(false, error) && absent(live) && ours(disabled));
    assert(change(true, error) && !change(false, error) && ours(disabled));
    fs::current_path(old);
    fs::remove_all(root);
}
