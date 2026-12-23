// Board profiles (cmake/board_profile.cmake): which wifi.local, nvr.local and board.local the build reads, and the
// time zone it gets. It runs the build's own readers (board_profile_gen.cmake, cmake -P) from a made up repo folder
// whose parent holds fake files, so the real files next to the repo are never read.
//   test_board_profile <build dir> <board_profile_gen.cmake> <repo>/cmake <repo>/main/main.cpp
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char *DEFAULT_TZ = "EST5EDT,M3.2.0,M11.1.0";

static fs::path s_root;
static std::string s_gen;
static std::string s_cmake_dir;

static void write_file(const fs::path &path, const std::string &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static std::string read_file(const fs::path &path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The value of "#define <name> <value>" in a generated header ("" when the line is missing).
static std::string define_of(const std::string &header, const std::string &name)
{
    std::string key = "#define " + name + " ";
    size_t at = header.find(key);
    if (at == std::string::npos) {
        return "";
    }
    size_t end = header.find('\n', at);
    return header.substr(at + key.size(), end - at - key.size());
}

struct Run {
    int code;
    std::string wifi;
    std::string nvr;
    std::string board;
    std::string cameras;
    std::string log;
};

// Runs the readers as the build does from <root>/repo (so ../ is <root>), with extra -D arguments.
static Run run(const std::string &name, const std::string &args)
{
    fs::path out = s_root / "out" / name;
    fs::remove_all(out);
    fs::create_directories(out);
    std::string cmd = "cd '" + (s_root / "repo").string() + "' && cmake -DCMAKE_DIR='" + s_cmake_dir + "' -DOUT='" +
                      out.string() + "' " + args + " -P '" + s_gen + "' > '" + (out / "log").string() + "' 2>&1";
    Run r;
    r.code = std::system(cmd.c_str());
    r.wifi = read_file(out / "wifi_config.h");
    r.nvr = read_file(out / "nvr_config.h");
    r.board = read_file(out / "board_config.h");
    r.cameras = read_file(out / "camera_config.h");
    r.log = read_file(out / "log");
    return r;
}

static bool quoted(const std::string &value, const std::string &want)
{
    return value == "\"" + want + "\"";
}

static void setup()
{
    fs::remove_all(s_root);
    fs::create_directories(s_root / "repo");
    // Next to the repo, where Sandy's build reads its files.
    write_file(s_root / "wifi.local", "SSID=TestNet\nPASSWORD=test-wifi-pass\n");
    write_file(s_root / "nvr.local", "HOST=10.0.0.50\nUSERNAME=testuser\nPASSWORD=test-nvr-pass\n");
    // A full profile.
    write_file(s_root / "profile" / "wifi.local", "SSID=ProfileNet\r\nPASSWORD=profile-wifi-pass\r\n");
    write_file(s_root / "profile" / "nvr.local",
               "HOST=192.168.7.7\nUSERNAME=profileuser\nPASSWORD=profile-nvr-pass\nHTTP_PORT=8080\n");
    write_file(s_root / "profile" / "board.local", "# a comment\nTZ=CET-1CEST,M3.5.0,M10.5.0/3\nBOARD_NAME=Test Board\n");
    // A profile with Wi-Fi only: its NVR login stays empty, never the one next to the repo.
    write_file(s_root / "partial" / "wifi.local", "SSID=PartialNet\nPASSWORD=partial-wifi-pass\n");
    write_file(s_root / "explicit_wifi.local", "SSID=ExplicitNet\nPASSWORD=explicit-wifi-pass\n");
}

static bool no_secret_in(const std::string &log)
{
    for (const char *secret : {"test-wifi-pass", "test-nvr-pass", "profile-wifi-pass", "profile-nvr-pass",
                               "partial-wifi-pass", "explicit-wifi-pass", "testuser", "profileuser"}) {
        if (log.find(secret) != std::string::npos) {
            return false;
        }
    }
    return true;
}

static void test_default_reads_next_to_repo()
{
    Run r = run("default", "");
    CHECK(r.code == 0, "the readers failed with no profile:\n%s", r.log.c_str());
    CHECK(define_of(r.wifi, "WIFI_STATION_CONFIGURED") == "1", "Wi-Fi not configured from ../wifi.local");
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_SSID"), "TestNet"), "SSID is %s, want TestNet from ../wifi.local",
          define_of(r.wifi, "WIFI_STATION_SSID").c_str());
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_PASSWORD"), "test-wifi-pass"), "the password is not ../wifi.local's");
    CHECK(define_of(r.nvr, "NVR_CONFIGURED") == "1", "NVR not configured from ../nvr.local");
    CHECK(quoted(define_of(r.nvr, "NVR_HOST"), "10.0.0.50"), "NVR host is %s, want 10.0.0.50 from ../nvr.local",
          define_of(r.nvr, "NVR_HOST").c_str());
    CHECK(quoted(define_of(r.nvr, "NVR_USERNAME"), "testuser"), "NVR username is not ../nvr.local's");
    CHECK(define_of(r.nvr, "NVR_HTTP_PORT") == "80" && define_of(r.nvr, "NVR_RTSP_PORT") == "554",
          "NVR ports are not the defaults");
    CHECK(r.log.find("Board profile: none") != std::string::npos, "the configure log does not say no profile");
    CHECK(no_secret_in(r.log), "the configure log prints a password or username:\n%s", r.log.c_str());
    printf("ok   no profile: wifi.local and nvr.local are read next to the repo, as before profiles\n");
}

static void test_tz_default_and_override()
{
    Run r = run("tz_default", "");
    CHECK(quoted(define_of(r.board, "BOARD_TZ"), DEFAULT_TZ), "TZ is %s with no board.local, want %s",
          define_of(r.board, "BOARD_TZ").c_str(), DEFAULT_TZ);
    CHECK(quoted(define_of(r.board, "BOARD_NAME"), ""), "the board has a name with no board.local");

    write_file(s_root / "board.local", "BOARD_NAME=Name Only\n");
    r = run("tz_name_only", "");
    CHECK(quoted(define_of(r.board, "BOARD_TZ"), DEFAULT_TZ), "TZ is %s for a board.local with no TZ line",
          define_of(r.board, "BOARD_TZ").c_str());
    CHECK(quoted(define_of(r.board, "BOARD_NAME"), "Name Only"), "name is %s", define_of(r.board, "BOARD_NAME").c_str());

    write_file(s_root / "board.local", "TZ=PST8PDT,M3.2.0,M11.1.0\n");
    r = run("tz_next_to_repo", "");
    CHECK(quoted(define_of(r.board, "BOARD_TZ"), "PST8PDT,M3.2.0,M11.1.0"), "TZ is %s, want ../board.local's",
          define_of(r.board, "BOARD_TZ").c_str());

    write_file(s_root / "board.local", "TZ=EST\"5\n");
    r = run("tz_bad", "");
    CHECK(r.code != 0, "a TZ with a quote in it was taken");
    fs::remove(s_root / "board.local");

    r = run("tz_profile", "-DBOARD_PROFILE='" + (s_root / "profile").string() + "'");
    CHECK(quoted(define_of(r.board, "BOARD_TZ"), "CET-1CEST,M3.5.0,M10.5.0/3"), "TZ is %s, want the profile's",
          define_of(r.board, "BOARD_TZ").c_str());
    CHECK(quoted(define_of(r.board, "BOARD_NAME"), "Test Board"), "name is %s, want the profile's",
          define_of(r.board, "BOARD_NAME").c_str());
    printf("ok   time zone: New York with no board.local or no TZ line, else board.local's; a bad TZ stops the build\n");
}

// The camera order with board.local's CAMERA_ORDER= and CAMERA_HIDE= (the header lists the shown channels in order).
static void test_camera_order()
{
    Run r = run("cam_default", "");
    CHECK(r.code == 0, "the readers failed with no board.local:\n%s", r.log.c_str());
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "3, 8, 4, 5, 6, 2, 7" &&
          define_of(r.cameras, "CAMERA_ORDER_COUNT") == "7",
          "no board.local: the order is %s, want the built in 3, 8, 4, 5, 6, 2, 7 (channel 1 hidden)",
          define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());

    write_file(s_root / "board.local", "TZ=PST8PDT,M3.2.0,M11.1.0\nBOARD_NAME=No cameras\n");
    r = run("cam_no_keys", "");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "3, 8, 4, 5, 6, 2, 7",
          "a board.local with no camera keys changed the order to %s", define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());

    write_file(s_root / "board.local", "CAMERA_ORDER=1,2,3,4,5,6,7,8\n");
    r = run("cam_plain", "");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "1, 2, 3, 4, 5, 6, 7, 8" &&
          define_of(r.cameras, "CAMERA_ORDER_COUNT") == "8",
          "CAMERA_ORDER alone: the order is %s, want all eight with nothing hidden",
          define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());

    write_file(s_root / "board.local", "CAMERA_HIDE=\n");
    r = run("cam_hide_none", "");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "1, 2, 3, 4, 5, 6, 7, 8",
          "an empty CAMERA_HIDE: the order is %s, want 1 to 8", define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());

    write_file(s_root / "board.local", "CAMERA_ORDER= 6 4\r\nCAMERA_HIDE=2,4\r\n");
    r = run("cam_mixed", "");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "6, 1, 3, 5, 7, 8" &&
          define_of(r.cameras, "CAMERA_ORDER_COUNT") == "6",
          "spaces, CRLF and a listed channel that is hidden: the order is %s, want 6, 1, 3, 5, 7, 8",
          define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());

    for (const char *bad : {"CAMERA_ORDER=1,9\n", "CAMERA_ORDER=0\n", "CAMERA_ORDER=3,3\n", "CAMERA_HIDE=x\n",
                            "CAMERA_HIDE=1,2,3,4,5,6,7,8\n"}) {
        write_file(s_root / "board.local", bad);
        r = run("cam_bad", "");
        CHECK(r.code != 0, "a bad camera setting was taken: %s", bad);
    }
    fs::remove(s_root / "board.local");

    r = run("cam_profile", "-DBOARD_PROFILE='" + (s_root / "profile").string() + "'");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "3, 8, 4, 5, 6, 2, 7",
          "a profile whose board.local has no camera keys: the order is %s", define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());
    write_file(s_root / "camprofile" / "board.local", "CAMERA_ORDER=8,7\nCAMERA_HIDE=1\n");
    r = run("cam_profile_set", "-DBOARD_PROFILE='" + (s_root / "camprofile").string() + "'");
    CHECK(define_of(r.cameras, "CAMERA_ORDER_LIST") == "8, 7, 2, 3, 4, 5, 6",
          "the profile's camera keys: the order is %s, want 8, 7, 2, 3, 4, 5, 6",
          define_of(r.cameras, "CAMERA_ORDER_LIST").c_str());
    printf("ok   cameras: the built in order with no camera keys, else CAMERA_ORDER then the rest, without "
           "CAMERA_HIDE; bad channels stop the build\n");
}

static void test_profile_files_are_read()
{
    std::string profile = "-DBOARD_PROFILE='" + (s_root / "profile").string() + "'";
    Run r = run("profile", profile);
    CHECK(r.code == 0, "the readers failed with a profile:\n%s", r.log.c_str());
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_SSID"), "ProfileNet"), "SSID is %s, want the profile's",
          define_of(r.wifi, "WIFI_STATION_SSID").c_str());
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_PASSWORD"), "profile-wifi-pass"),
          "the password is not the profile's (CRLF lines)");
    CHECK(quoted(define_of(r.nvr, "NVR_HOST"), "192.168.7.7"), "NVR host is %s, want the profile's",
          define_of(r.nvr, "NVR_HOST").c_str());
    CHECK(define_of(r.nvr, "NVR_HTTP_PORT") == "8080", "NVR HTTP port is %s, want 8080",
          define_of(r.nvr, "NVR_HTTP_PORT").c_str());
    CHECK(no_secret_in(r.log), "the configure log prints a password or username:\n%s", r.log.c_str());

    r = run("partial", "-DBOARD_PROFILE='" + (s_root / "partial").string() + "'");
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_SSID"), "PartialNet"), "SSID is %s, want the partial profile's",
          define_of(r.wifi, "WIFI_STATION_SSID").c_str());
    CHECK(define_of(r.nvr, "NVR_CONFIGURED") == "0" && quoted(define_of(r.nvr, "NVR_USERNAME"), ""),
          "a profile with no nvr.local took the NVR login next to the repo");

    r = run("explicit", profile + " -DWIFI_LOCAL_FILE='" + (s_root / "explicit_wifi.local").string() + "'");
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_SSID"), "ExplicitNet"), "SSID is %s, want -DWIFI_LOCAL_FILE's",
          define_of(r.wifi, "WIFI_STATION_SSID").c_str());
    CHECK(quoted(define_of(r.nvr, "NVR_HOST"), "192.168.7.7"), "-DWIFI_LOCAL_FILE moved the NVR file off the profile");

    // A build folder made before profiles cached WIFI_LOCAL_FILE as the file next to the repo: a profile still wins.
    r = run("old_cache", profile + " -DWIFI_LOCAL_FILE='" + (s_root / "repo").string() + "/../wifi.local'");
    CHECK(quoted(define_of(r.wifi, "WIFI_STATION_SSID"), "ProfileNet"),
          "SSID is %s: the old cached path next to the repo beat the profile", define_of(r.wifi, "WIFI_STATION_SSID").c_str());

    r = run("missing", "-DBOARD_PROFILE='" + (s_root / "no_such_profile").string() + "'");
    CHECK(r.code != 0, "a profile folder that does not exist was taken");
    printf("ok   profile: its wifi.local, nvr.local and board.local are read, never the ones next to the repo; "
           "-DWIFI_LOCAL_FILE still wins\n");
}

static void test_main_uses_board_tz(const std::string &main_cpp_path)
{
    std::string main_cpp = read_file(main_cpp_path);
    CHECK(main_cpp.find("setenv(\"TZ\", BOARD_TZ, 1)") != std::string::npos, "main.cpp does not set TZ from BOARD_TZ");
    CHECK(main_cpp.find("EST5EDT") == std::string::npos, "main.cpp still hard codes the New York time zone");
    CHECK(main_cpp.find("BOARD_NAME") != std::string::npos, "main.cpp does not log the board name");
    printf("ok   main.cpp: the clock's time zone comes from board.local, and the board name is logged\n");
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        printf("usage: %s <build dir> <board_profile_gen.cmake> <repo>/cmake <repo>/main/main.cpp\n", argv[0]);
        return 2;
    }
    s_root = fs::absolute(fs::path(argv[1]) / "board_profile");
    s_gen = fs::absolute(argv[2]).string();
    s_cmake_dir = fs::absolute(argv[3]).string();
    setup();
    test_default_reads_next_to_repo();
    test_tz_default_and_override();
    test_profile_files_are_read();
    test_camera_order();
    test_main_uses_board_tz(argv[4]);
    if (s_failures) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    return 0;
}
