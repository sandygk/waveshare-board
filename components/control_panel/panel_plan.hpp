#pragma once

#include <cstdint>
#include "panel_paint.hpp"

// What each control panel tick sends while LVGL owns the panel (control_panel.cpp's push), with the dim's level
// changing as the sheet moves (keep_for_edge). Host tested (test/host/test_control_panel.cpp).
//
// A level change touches every row under the sheet, and at the display's 40 MHz all 480 rows take 23 ms on the bus
// plus about 7 ms of address commands (one per 10 row part), so a tick that moved the sheet and sent the whole screen
// at the new level took about 31 ms (measured on the board, 2026-12-06). So each tick sends at most FRAME_ROWS rows:
// the sheet's rows that changed always (they never lag), then the rows under it that are not at the sheet's level yet,
// going on each tick from where the last one stopped. A row under the sheet is at most a tick behind, one or two
// levels of DIM_STEPS (3 or 6 % of the brightness), and every row is at the level once the sheet stops.
namespace control_panel {

// Rows a tick sends at most: 368 rows are 17.7 ms on the bus at 40 MHz and about 6 ms of commands, under 25 ms.
constexpr int FRAME_ROWS = 368;

// A run of rows [y0, y1) that show the app (even boundaries).
struct Run {
    int y0 = 0;
    int y1 = 0;
};

// One tick's rows: [0, direct_rows) are all sheet (painted whole, nothing read), then runs of rows that need the
// app's pixels (from the screen copy, or LVGL), sorted and apart.
struct TickPlan {
    static constexpr int MAX_RUNS = 8;
    int direct_rows = 0;
    int nruns = 0;
    Run runs[MAX_RUNS];

    int app_rows() const
    {
        int n = 0;
        for (int i = 0; i < nruns; i++) {
            n += runs[i].y1 - runs[i].y0;
        }
        return n;
    }
    int rows() const
    {
        return direct_rows + app_rows();
    }
    bool none() const
    {
        return rows() <= 0;
    }
};

// The level each row pair under the sheet shows on the panel, and the plan for each tick from it.
class PanelRows {
public:
    static constexpr int PAIRS = SCREEN / 2;
    static constexpr uint8_t SHEET = 255;    // under the sheet (its rows are sent from send_plan's part)
    static constexpr uint8_t UNKNOWN = 254;  // another task sent to the panel: sent again before it counts

    PanelRows()
    {
        reset(32);
    }

    // Every row shows the app at keep (32: as LVGL drew it), or UNKNOWN.
    void reset(uint8_t keep)
    {
        for (int i = 0; i < PAIRS; i++) {
            _keep[i] = keep;
        }
        _cursor = 0;
    }

    // The level a row shows (SHEET, UNKNOWN or 0..32).
    uint8_t keep_at(int y) const
    {
        return _keep[clamp_pair(y / 2)];
    }

    // Row pairs from first_free (below the sheet) that are not at keep.
    int lagging(const PaintState &b) const
    {
        int n = 0;
        for (int pr = below(b) / 2; pr < PAIRS; pr++) {
            n += (_keep[pr] != (uint8_t)b.keep) ? 1 : 0;
        }
        return n;
    }

    // The panel shows a (every row the plans before sent); b is the state now. budget: rows at most, past the
    // sheet's own (which always go). Marks what the plan sends as sent.
    TickPlan plan(const PaintState &a, const PaintState &b, int budget = FRAME_ROWS)
    {
        TickPlan t;
        SendPlan s = send_plan(a, b, false);
        t.direct_rows = s.direct_rows;
        int band0 = s.app_y0;
        int band1 = s.app_y1;
        if (band1 > band0) {
            add(t, band0, band1);
        }
        int first = below(b);
        // The sheet's rows (and its corner rows, which show the app round its edge) are the sheet's from now on;
        // rows the band sent below the sheet (uncovered by a move up) are at b's level.
        for (int pr = 0; pr < first / 2; pr++) {
            _keep[pr] = SHEET;
        }
        for (int pr = first / 2; pr < band1 / 2; pr++) {
            _keep[pr] = (uint8_t)b.keep;
        }
        int left = budget - t.rows();
        if (first >= SCREEN) {
            return t;
        }
        // The rows under the sheet not at b's level: from the cursor down, then from the sheet's edge up to it.
        int start = (_cursor > first) ? _cursor : first;
        int y = scan(t, b, start, SCREEN, &left);
        if ((left > 0) && (y >= SCREEN)) {
            y = scan(t, b, first, start, &left);
        }
        _cursor = (y >= SCREEN) ? first : y;
        return t;
    }

private:
    static int clamp_pair(int pr)
    {
        return (pr < 0) ? 0 : ((pr >= PAIRS) ? PAIRS - 1 : pr);
    }

    // The first row below the sheet's rows (even): under round corners included.
    static int below(const PaintState &b)
    {
        int e = (b.edge < 0) ? 0 : ((b.edge > SHEET_H) ? SHEET_H : b.edge);
        return (e + 1) & ~1;
    }

    // Adds run [y0, y1), joined to the last one when they touch. False when there is no room for another run.
    static bool add(TickPlan &t, int y0, int y1)
    {
        if ((t.nruns > 0) && (t.runs[t.nruns - 1].y1 == y0)) {
            t.runs[t.nruns - 1].y1 = y1;
            return true;
        }
        if (t.nruns >= TickPlan::MAX_RUNS) {
            return false;
        }
        t.runs[t.nruns].y0 = y0;
        t.runs[t.nruns].y1 = y1;
        t.nruns++;
        return true;
    }

    // Adds the row pairs in [y0, y1) that are not at b's level while *left allows, marking them; returns where it
    // stopped (y1 when it got through).
    int scan(TickPlan &t, const PaintState &b, int y0, int y1, int *left)
    {
        uint8_t want = (uint8_t)b.keep;
        int y = y0;
        while (y < y1) {
            if (_keep[y / 2] == want) {
                y += 2;
                continue;
            }
            if (*left < 2) {
                return y;
            }
            int e = y;
            while ((e < y1) && (_keep[e / 2] != want) && (*left >= 2)) {
                e += 2;
                *left -= 2;
            }
            if (!add(t, y, e)) {
                *left += e - y;
                return y;
            }
            for (int pr = y / 2; pr < e / 2; pr++) {
                _keep[pr] = want;
            }
            y = e;
        }
        return y;
    }

    uint8_t _keep[PAIRS];
    int _cursor = 0;
};

} // namespace control_panel
