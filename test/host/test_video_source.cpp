#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "video_source.hpp"

using esp_brookesia::apps::video::FrameSource;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::vector<uint8_t> read_all(const std::string &path)
{
    std::vector<uint8_t> data;
    FILE *f = fopen(path.c_str(), "rb");
    if (f == nullptr) {
        return data;
    }
    uint8_t buf[65536];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        data.insert(data.end(), buf, buf + n);
    }
    fclose(f);
    return data;
}

static bool file_exists(const std::string &path)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (f == nullptr) {
        return false;
    }
    fclose(f);
    return true;
}

static std::vector<std::vector<uint8_t>> split_jpegs(const std::vector<uint8_t> &d)
{
    std::vector<std::vector<uint8_t>> frames;
    size_t pos = 0;
    while (pos + 1 < d.size()) {
        size_t s = pos;
        while (s + 1 < d.size() && !(d[s] == 0xFF && d[s + 1] == 0xD8)) {
            s++;
        }
        size_t e = s + 2;
        while (e + 1 < d.size() && !(d[e] == 0xFF && d[e + 1] == 0xD9)) {
            e++;
        }
        if (e + 1 >= d.size()) {
            break;
        }
        frames.emplace_back(d.begin() + s, d.begin() + e + 2);
        pos = e + 2;
    }
    return frames;
}

static void write_file(const std::string &path, const std::vector<uint8_t> &data)
{
    FILE *f = fopen(path.c_str(), "wb");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}

static std::vector<uint8_t> fake_jpeg(size_t len, uint8_t fill)
{
    std::vector<uint8_t> j(len, fill);
    j[0] = 0xFF;
    j[1] = 0xD8;
    j[len / 3] = 0xFF;
    j[len / 3 + 1] = 0x00;
    j[len / 2] = 0xD9;
    j[len - 2] = 0xFF;
    j[len - 1] = 0xD9;
    return j;
}

static void expect_frames(FrameSource &src, const std::vector<std::vector<uint8_t>> &want, const char *what,
                          size_t cap = 256 * 1024)
{
    std::vector<uint8_t> buf(cap);
    for (size_t pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < want.size(); i++) {
            int n = src.next(buf.data(), buf.size());
            if (want[i].size() > cap) {
                CHECK(n == 0, "%s pass %zu frame %zu: oversize frame returned %d, want 0", what, pass, i, n);
                continue;
            }
            bool same = (n == (int)want[i].size()) && (memcmp(buf.data(), want[i].data(), want[i].size()) == 0);
            CHECK(same, "%s pass %zu frame %zu: got %d bytes, want %zu", what, pass, i, n, want[i].size());
            if (!same) {
                return;
            }
        }
    }
}

static void test_real_mjpeg(const std::string &media)
{
    std::string path = media + "/bunny_480_5s.mjpeg";
    std::vector<uint8_t> data = read_all(path);
    CHECK(!data.empty(), "could not read %s", path.c_str());
    std::vector<std::vector<uint8_t>> frames = split_jpegs(data);
    CHECK(frames.size() == 100, "reference split found %zu frames, want 100", frames.size());

    FrameSource file;
    CHECK(file.openFile(path.c_str()), "openFile failed");
    CHECK(!file.isAvi(), "mjpeg detected as AVI");
    CHECK(file.frameUs() == FrameSource::DEFAULT_FRAME_US, "frame time %u", (unsigned)file.frameUs());
    expect_frames(file, frames, "mjpeg file");

    FrameSource mem;
    CHECK(mem.openMemory(data.data(), data.size()), "openMemory failed");
    expect_frames(mem, frames, "mjpeg memory");
    CHECK(mem.rewind(), "rewind failed");
    expect_frames(mem, frames, "mjpeg memory after rewind");
    printf("ok   real MJPEG: 100 frames from file and memory, twice around the loop\n");
}

static void test_real_avi(const std::string &media)
{
    std::string path = media + "/bunny_480.avi";
    FrameSource src;
    CHECK(src.openFile(path.c_str()), "open AVI failed");
    CHECK(src.isAvi(), "AVI not detected");
    CHECK(src.frameUs() == 50000, "AVI frame time %u, want 50000", (unsigned)src.frameUs());
    std::vector<uint8_t> buf(256 * 1024);
    int count = 0;
    std::vector<uint8_t> first;
    bool all_jpeg = true;
    for (int i = 0; i < 1201; i++) {
        int n = src.next(buf.data(), buf.size());
        if (n <= 0) {
            all_jpeg = false;
            break;
        }
        bool jpeg = buf[0] == 0xFF && buf[1] == 0xD8 && buf[n - 2] == 0xFF && buf[n - 1] == 0xD9;
        all_jpeg = all_jpeg && jpeg;
        if (i == 0) {
            first.assign(buf.begin(), buf.begin() + n);
        }
        if (i == 1200) {
            CHECK(first.size() == (size_t)n && memcmp(first.data(), buf.data(), n) == 0,
                  "frame 1200 is not frame 0 after looping");
        }
        count++;
    }
    CHECK(all_jpeg && count == 1201, "AVI: %d frames read, all JPEG %d", count, all_jpeg);
    printf("ok   real AVI: 1200 frames, 20 fps from avih, loops back to frame 0\n");
}

static void test_boundaries(const std::string &tmp)
{
    const size_t chunk = 8 * 1024;
    std::vector<std::vector<uint8_t>> frames;
    std::vector<uint8_t> stream = {0x00, 0xFF, 0x12, 0xD8, 0x33};
    frames.push_back(fake_jpeg(chunk - stream.size() - 1 + 2, 0x11));
    stream.insert(stream.end(), frames.back().begin(), frames.back().end());
    stream.push_back(0xFF);
    while ((stream.size() % chunk) != chunk - 1) {
        stream.push_back(0x42);
    }
    frames.push_back(fake_jpeg(3000, 0x22));
    stream.insert(stream.end(), frames.back().begin(), frames.back().end());
    frames.push_back(fake_jpeg(300 * 1024, 0x33));
    stream.insert(stream.end(), frames.back().begin(), frames.back().end());
    frames.push_back(fake_jpeg(5000, 0x44));
    stream.insert(stream.end(), frames.back().begin(), frames.back().end());
    stream.insert(stream.end(), {0xFF, 0xD8, 0x01, 0x02});

    std::string path = tmp + "/boundaries.mjpeg";
    write_file(path, stream);
    FrameSource src;
    CHECK(src.openFile(path.c_str()), "open boundaries file failed");
    expect_frames(src, frames, "boundary file", 256 * 1024);
    FrameSource mem;
    CHECK(mem.openMemory(stream.data(), stream.size()), "open boundaries memory failed");
    expect_frames(mem, frames, "boundary memory", 256 * 1024);
    printf("ok   synthetic MJPEG: markers split across reads, junk between frames, oversize frame skipped, "
           "truncated tail ignored\n");
}

static void test_empty(const std::string &tmp)
{
    std::string path = tmp + "/empty.mjpeg";
    write_file(path, std::vector<uint8_t>(20000, 0x5A));
    FrameSource src;
    CHECK(src.openFile(path.c_str()), "open empty failed");
    std::vector<uint8_t> buf(1024);
    CHECK(src.next(buf.data(), buf.size()) == -1, "file with no frames should return -1");

    std::string avi = tmp + "/bad.avi";
    write_file(avi, std::vector<uint8_t> {'R', 'I', 'F', 'F', 4, 0, 0, 0, 'A', 'V', 'I', ' '});
    FrameSource bad;
    CHECK(!bad.openFile(avi.c_str()), "AVI without movi list should not open");
    printf("ok   no frames: returns -1; AVI without movi list is refused\n");
}

static void test_play_once(const std::string &tmp)
{
    std::vector<std::vector<uint8_t>> frames = {fake_jpeg(4000, 0x11), fake_jpeg(9000, 0x22), fake_jpeg(2000, 0x33)};
    std::vector<uint8_t> stream;
    for (auto &f : frames) {
        stream.insert(stream.end(), f.begin(), f.end());
    }
    std::string path = tmp + "/once.mjpeg";
    write_file(path, stream);
    std::vector<uint8_t> buf(64 * 1024);

    FrameSource once;
    once.setLoop(false);
    CHECK(once.openFile(path.c_str()), "open once failed");
    for (size_t i = 0; i < frames.size(); i++) {
        CHECK(once.next(buf.data(), buf.size()) == (int)frames[i].size(), "once frame %zu", i);
    }
    CHECK(once.next(buf.data(), buf.size()) == FrameSource::END, "play once must report END after the last frame");
    CHECK(once.next(buf.data(), buf.size()) == FrameSource::END, "and keep reporting END");

    FrameSource again;
    again.setLoop(false);
    CHECK(again.openFile(path.c_str()), "reopen failed");
    CHECK(again.next(buf.data(), buf.size()) == (int)frames[0].size(), "a new file starts from its first frame");

    FrameSource looping;
    CHECK(looping.openFile(path.c_str()), "open looping failed");
    for (size_t i = 0; i < 2 * frames.size(); i++) {
        CHECK(looping.next(buf.data(), buf.size()) == (int)frames[i % frames.size()].size(), "loop frame %zu", i);
    }

    FrameSource empty;
    empty.setLoop(false);
    std::string blank = tmp + "/once_empty.mjpeg";
    write_file(blank, std::vector<uint8_t>(5000, 0x5A));
    CHECK(empty.openFile(blank.c_str()), "open blank failed");
    CHECK(empty.next(buf.data(), buf.size()) == -1, "a file with no frames is still -1, not END");
    printf("ok   play once: frames then END, looping still wraps, an empty file stays -1\n");
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: test_video_source <media/videos dir> <tmp dir>\n");
        return 2;
    }
    // The Big Buck Bunny clips live in media/videos next to the repo, which a fresh clone does not have.
    const std::string media = argv[1];
    if (file_exists(media + "/bunny_480_5s.mjpeg")) {
        test_real_mjpeg(media);
    } else {
        printf("skip real MJPEG: no %s/bunny_480_5s.mjpeg\n", media.c_str());
    }
    if (file_exists(media + "/bunny_480.avi")) {
        test_real_avi(media);
    } else {
        printf("skip real AVI: no %s/bunny_480.avi\n", media.c_str());
    }
    test_boundaries(argv[2]);
    test_empty(argv[2]);
    test_play_once(argv[2]);
    if (s_failures) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    printf("all frame source checks passed\n");
    return 0;
}
