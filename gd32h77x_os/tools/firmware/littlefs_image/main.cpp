// Offline image builder. Links the same namespaced LittleFS as the firmware.
#include "gd32_lfs_config.h"
#include "vendor/lfs.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
using namespace std;

namespace {
constexpr uint32_t sector = 4096;
constexpr uint32_t page = 256;
constexpr uint32_t max_size = 32 * 1024 * 1024;
vector<uint8_t> image;
lfs_t volume{};
lfs_config cfg{};
uint8_t rbuf[page], wbuf[page], lookahead[128];

void require(bool condition, const string &why)
{
    if (!condition) throw runtime_error(why);
}

bool valid(lfs_block_t block, lfs_off_t offset, lfs_size_t len)
{
    return block < cfg.block_count && offset < sector && len <= sector - offset;
}

int read_block(const lfs_config *, lfs_block_t b, lfs_off_t off, void *buf, lfs_size_t n)
{
    if (!valid(b, off, n)) return LFS_ERR_IO;
    memcpy(buf, image.data() + sector * b + off, n);
    return 0;
}

int prog_block(const lfs_config *, lfs_block_t b, lfs_off_t off, const void *buf, lfs_size_t n)
{
    if (!valid(b, off, n) || off % page || n % page) return LFS_ERR_IO;
    auto dst = image.data() + sector * b + off;
    auto src = static_cast<const uint8_t *>(buf);
    for (uint32_t i = 0; i < n; ++i) {
        if ((dst[i] & src[i]) != src[i]) return LFS_ERR_CORRUPT;
        dst[i] = src[i];
    }
    return 0;
}

int erase_block(const lfs_config *, lfs_block_t b)
{
    if (!valid(b, 0, sector)) return LFS_ERR_IO;
    memset(image.data() + sector * b, 0xff, sector);
    return 0;
}

void configure(uintmax_t bytes)
{
    require(bytes >= sector * 2 && bytes <= max_size && bytes % sector == 0,
            "size must be a multiple of 4096 between 8192 and 33554432");
    image.assign(bytes, 0xff);
    cfg.read = read_block;
    cfg.prog = prog_block;
    cfg.erase = erase_block;
    cfg.sync = [](const lfs_config *) { return 0; };
    cfg.read_size = 16;
    cfg.prog_size = cfg.cache_size = page;
    cfg.block_size = sector;
    cfg.block_count = bytes / sector;
    cfg.block_cycles = 500;
    cfg.lookahead_size = sizeof(lookahead);
    cfg.read_buffer = rbuf;
    cfg.prog_buffer = wbuf;
    cfg.lookahead_buffer = lookahead;
}

using Tree = map<string, bool>; // sorted relative path -> is directory

Tree scan(const fs::path &root)
{
    Tree result;
    for (const auto &item : fs::recursive_directory_iterator(root)) {
        auto name = item.path().lexically_relative(root).generic_string();
        require(!item.is_symlink() && (item.is_directory() || item.is_regular_file()), "unsupported input: " + name);
        require(item.path().filename().string().size() <= LFS_NAME_MAX && name.find_first_of("\\:") == string::npos,
                "invalid path: " + name);
        result.emplace(name, item.is_directory());
    }
    return result;
}

void transfer(const fs::path &root, const string &name, bool write)
{
    ifstream src(root / name, ios::binary);
    require(src.good(), "cannot open: " + name);
    lfs_file_t file{};
    lfs_file_config fcfg{};
    uint8_t cache[page];
    fcfg.buffer = cache;
    int flags = write ? (LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL) : LFS_O_RDONLY;
    require(!lfs_file_opencfg(&volume, &file, name.c_str(), flags, &fcfg), "open failed: " + name);
    array<char, sector> data, check;
    while (src) {
        src.read(data.data(), data.size());
        int n = static_cast<int>(src.gcount());
        if (!n) break;
        if (write) {
            require(lfs_file_write(&volume, &file, data.data(), n) == n, "write failed (image full?): " + name);
        } else {
            require(lfs_file_read(&volume, &file, check.data(), n) == n && !memcmp(data.data(), check.data(), n),
                    "content mismatch: " + name);
        }
    }
    require(src.eof() && !src.bad(), "input read error: " + name);
    if (!write) require(lfs_file_read(&volume, &file, check.data(), 1) == 0, "wrong length: " + name);
    require(!lfs_file_close(&volume, &file), "close failed: " + name);
}

void validate(const fs::path &root, const Tree &tree)
{
    require(!lfs_mount(&volume, &cfg), "cannot mount image");
    vector<string> dirs{""};
    size_t found = 0;
    while (!dirs.empty()) {
        string base = dirs.back();
        dirs.pop_back();
        lfs_dir_t dir{};
        require(!lfs_dir_open(&volume, &dir, base.c_str()), "directory open failed: " + base);
        lfs_info info{};
        int rc;
        while ((rc = lfs_dir_read(&volume, &dir, &info)) > 0) {
            if (!strcmp(info.name, ".") || !strcmp(info.name, "..")) continue;
            auto name = base.empty() ? string(info.name) : base + "/" + info.name;
            auto entry = tree.find(name);
            require(entry != tree.end() && entry->second == (info.type == LFS_TYPE_DIR), "unexpected entry: " + name);
            if (entry->second) dirs.push_back(name);
            else transfer(root, name, false);
            ++found;
        }
        require(rc == 0 && !lfs_dir_close(&volume, &dir), "directory read failed: " + base);
    }
    require(found == tree.size(), "missing entries");
    require(!lfs_unmount(&volume), "unmount failed");
}
} // namespace

int main(int argc, char **argv)
try {
    if (argc == 3 && string(argv[1]) == "check") {
        auto path = fs::canonical(argv[2]);
        configure(fs::file_size(path));
        ifstream src(path, ios::binary);
        src.read(reinterpret_cast<char *>(image.data()), image.size());
        require(src.good(), "image read failed");
        require(!lfs_mount(&volume, &cfg), "cannot mount LittleFS volume");
        auto check_block = [](void *, lfs_block_t block) {
            return block < cfg.block_count ? 0 : LFS_ERR_CORRUPT;
        };
        require(!lfs_fs_traverse(&volume, check_block, nullptr), "invalid LittleFS block chain");
        require(!lfs_unmount(&volume), "unmount failed");
        return 0;
    }
    bool pack = argc >= 2 && string(argv[1]) == "pack";
    require((pack && (argc == 4 || argc == 5)) || (argc == 4 && string(argv[1]) == "verify"),
            "usage: littlefs_image pack DIR IMAGE [BYTES] | verify DIR IMAGE | check IMAGE");
    auto root = fs::canonical(argv[2]);
    auto path = fs::weakly_canonical(fs::absolute(argv[3]));
    auto relative = path.lexically_relative(root);
    require(!relative.empty() && *relative.begin() == "..", "image must be outside input tree");
    auto tree = scan(root);
    if (pack) {
        require(!fs::exists(path) && !fs::is_symlink(argv[3]), "output already exists");
        size_t end = 0;
        auto bytes = argc == 5 ? stoull(argv[4], &end) : max_size;
        require(argc != 5 || end == strlen(argv[4]), "invalid size");
        configure(bytes);
        require(!lfs_format(&volume, &cfg) && !lfs_mount(&volume, &cfg), "image setup failed");
        for (const auto &entry : tree) {
            if (entry.second) require(!lfs_mkdir(&volume, entry.first.c_str()), "mkdir failed: " + entry.first);
            else transfer(root, entry.first, true);
        }
        require(!lfs_unmount(&volume), "unmount failed");
        validate(root, tree);
        ofstream dest(path, ios::binary);
        dest.write(reinterpret_cast<const char *>(image.data()), image.size());
        dest.close();
        require(dest.good(), "output write failed");
    } else {
        configure(fs::file_size(path));
        ifstream src(path, ios::binary);
        src.read(reinterpret_cast<char *>(image.data()), image.size());
        require(src.good(), "image read failed");
        validate(root, tree);
    }
    cout << "verified " << tree.size() << " entries, " << image.size() << " bytes\n";
    return 0;
} catch (const exception &e) {
    cerr << e.what() << '\n';
    return 1;
}
