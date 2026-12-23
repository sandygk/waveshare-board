#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "close_on_home_plan.hpp"

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_app_on_screen_stays_open()
{
    CloseOnHomePlan plan = plan_close_on_home({3}, 3);
    CHECK(plan.close.empty(), "closed %zu apps, the one on screen should stay", plan.close.size());
}

static void test_app_sent_home_closes()
{
    // Brookesia pauses the app and clears the active app on home; it is still in the running list.
    CloseOnHomePlan plan = plan_close_on_home({3}, -1);
    CHECK(plan.close == std::vector<int>({3}), "app 3 should close after home");
}

static void test_only_the_app_on_screen_survives()
{
    CloseOnHomePlan plan = plan_close_on_home({4, 3}, 4);
    CHECK(plan.close == std::vector<int>({3}), "only app 3 (off screen) should close");
}

static void test_nothing_open()
{
    CloseOnHomePlan plan = plan_close_on_home({}, -1);
    CHECK(plan.close.empty(), "nothing to do with no app open");
}

// There is no recents screen (Sandy, 2026-12-06), so close_on_home no longer looks for it or sends the board home
// from it: home is the only way an app leaves the screen.
static void test_no_recents()
{
    std::string glue = read_file("../../main/close_on_home.cpp");
    CHECK(!glue.empty(), "could not read close_on_home.cpp");
    CHECK(glue.find("Recents") == std::string::npos && glue.find("recents") == std::string::npos,
          "close_on_home.cpp still reads the recents screen");
    CHECK(glue.find("sendNavigateEvent") == std::string::npos, "close_on_home.cpp still navigates home on its own");
    CHECK(glue.find("plan_close_on_home(running, (active != nullptr) ? active->getId() : -1)") != std::string::npos,
          "close_on_home.cpp plans from the running apps and the app on screen");
}

int main()
{
    test_app_on_screen_stays_open();
    test_app_sent_home_closes();
    test_only_the_app_on_screen_survives();
    test_nothing_open();
    test_no_recents();
    if (s_failures) {
        printf("%d close on home checks failed\n", s_failures);
        return 1;
    }
    printf("all close on home checks passed\n");
    return 0;
}
