#include "BGDisplayFaceRasterForecast.h"

#include <algorithm>
#include <vector>

#include "BGDisplayManager.h"
#include "DisplayManager.h"
#include "SettingsManager.h"
#include "globals.h"

// Map a glucose value to a display color using configured intervals
uint16_t BGDisplayFaceRasterForecast::colorForValue(int sgv) const {
    auto intervals = bgDisplayManager.getGlucoseIntervals();
    switch (intervals.getBGLevel(sgv)) {  // :contentReference[oaicite:3]{index=3}
        case BG_LEVEL::URGENT_HIGH:
            return BG_COLOR_URGENT;
        case BG_LEVEL::WARNING_HIGH:
            return BG_COLOR_WARNING;
        case BG_LEVEL::NORMAL:
            return BG_COLOR_NORMAL;
        case BG_LEVEL::WARNING_LOW:
            return BG_COLOR_WARNING;
        case BG_LEVEL::URGENT_LOW:
            return BG_COLOR_URGENT;
        default:
            return COLOR_GRAY;
    }
}

// Simple RGB565 dimmer (percentage 0..100). Keeps hue-ish, just scales component bits.
uint16_t BGDisplayFaceRasterForecast::dim(uint16_t c, uint8_t percent) const {
    // clamp
    if (percent > 100)
        percent = 100;
    uint32_t r = (c >> 11) & 0x1F;
    uint32_t g = (c >> 5) & 0x3F;
    uint32_t b = c & 0x1F;
    r = (r * percent) / 100;
    g = (g * percent) / 100;
    b = (b * percent) / 100;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// Row mapping (urgent high=0 ... urgent low=7)
// For values inside NORMAL, push rows into the interior by proportion (like getNormalIntervalYPosition).
int BGDisplayFaceRasterForecast::yForValue(int sgv) const {
    auto intervals = bgDisplayManager.getGlucoseIntervals();
    // mirror of the existing mapping used by BGDisplayFaceGraphBase::showGraph
    // :contentReference[oaicite:4]{index=4}
    switch (intervals.getBGLevel(sgv)) {
        case BG_LEVEL::URGENT_HIGH:
            return 0;
        case BG_LEVEL::WARNING_HIGH:
            return 1;
        case BG_LEVEL::WARNING_LOW:
            return 6;
        case BG_LEVEL::URGENT_LOW:
            return 7;
        case BG_LEVEL::NORMAL: {
            // Find normal band and interpolate to rows 2..5 (inclusive)
            GlucoseInterval normal{};
            for (const auto& it : intervals.intervals) {
                if (it.intarval_type == BG_LEVEL::NORMAL) {
                    normal = it;
                    break;
                }
            }
            int lo = normal.low_boundary, hi = normal.high_boundary;
            if (hi <= lo)
                return 4;                                    // fallback middle
            float t = (float)(sgv - lo) / (float)(hi - lo);  // 0..1
            int y = 5 - (int)roundf(t * 3.0f);               // map 0..1 into 5..2 (top = low)
            return std::max(2, std::min(5, y));
        }
        default:
            return 7;
    }
}

// Build minute-by-minute history series for the ribbon (newest last).
std::vector<int> BGDisplayFaceRasterForecast::makeHistorySeries(
    const std::list<GlucoseReading>& readings, uint16_t steps) const {
    // steps = kHistoryCols * kRows (pixels we will fill)
    std::vector<int> out;
    out.reserve(steps);

    if (readings.empty())
        return out;
    const auto newestEpoch = readings.back().epoch;

    // For each step (from oldest to newest), find the closest reading not after the step time.
    for (int i = steps - 1; i >= 0; --i) {
        unsigned long target = newestEpoch - (i * kSecondsPerStep);
        // Find latest reading with epoch <= target
        int chosen = -1;
        for (auto it = readings.rbegin(); it != readings.rend(); ++it) {
            if (it->epoch <= target) {
                chosen = it->sgv;
                break;
            }
        }
        if (chosen < 0) {
            // If we don’t have that density, just reuse the oldest we have
            chosen = readings.front().sgv;
        }
        out.push_back(chosen);
    }
    return out;
}

// Tiny linear forecast: kForecastCols * kRows steps ahead,
// using the last reading and its trend slope approximation.
// Can swap this for a real predictor later (if such an animal exists).
std::vector<int> BGDisplayFaceRasterForecast::makeForecastSeries(
    const GlucoseReading& last, uint8_t count) const {
    std::vector<int> out;
    out.reserve(count);

    // crude slope: trend ~ mg/dL per 5 minutes
    // Keep it conservative to avoid color jumps; use +/- 1 mg/dL per minute for gentle motion.
    int sgv = last.sgv;
    int deltaPerMin = 0;
    switch (last.trend) {
        case BG_TREND::DOUBLE_UP:
            deltaPerMin = +2;
            break;
        case BG_TREND::SINGLE_UP:
        case BG_TREND::FORTY_FIVE_UP:
            deltaPerMin = +1;
            break;
        case BG_TREND::FLAT:
            deltaPerMin = 0;
            break;
        case BG_TREND::FORTY_FIVE_DOWN:
        case BG_TREND::SINGLE_DOWN:
            deltaPerMin = -1;
            break;
        case BG_TREND::DOUBLE_DOWN:
            deltaPerMin = -2;
            break;
        default:
            deltaPerMin = 0;
            break;
    }

    for (uint8_t i = 0; i < count; ++i) {
        sgv += deltaPerMin;  // 1 step == 1 minute
        out.push_back(std::max(1, std::min(401, sgv)));
    }
    return out;
}

// Draw a series into vertical-wrapping columns.
// values.size() must be == numCols * kRows. If dimmed=true, apply ~40% brightness.
void BGDisplayFaceRasterForecast::drawVerticalRibbon(
    uint8_t startCol, uint8_t numCols, const std::vector<int>& values, bool dimmed) const {
    const uint16_t dimPct = dimmed ? 40 : 100;  // forecast gets dimmed
    uint16_t col = startCol;
    uint16_t idx = 0;
    for (uint8_t c = 0; c < numCols; ++c) {
        // draw bottom->top in this column
        for (uint8_t row = 0; row < kRows; ++row) {
            int v = values[idx++];
            uint16_t color = dim(colorForValue(v), dimPct);
            int y = 7 - row;  // bottom is y=7
            DisplayManager.drawPixel(col, y, color, false);
        }
        col++;
    }
}

void BGDisplayFaceRasterForecast::showReadings(
    const std::list<GlucoseReading>& readings, bool dataIsOld) const {
    DisplayManager.clearMatrix();

    // 1) HISTORY RIBBON (cols 0..11)
    const uint16_t historySteps = kHistoryCols * kRows;  // 96 minutes of “minute steps”
    auto hist = makeHistorySeries(readings, historySteps);
    if (!hist.empty()) {
        drawVerticalRibbon(/*start*/ 0, /*cols*/ kHistoryCols, hist, /*dimmed*/ false);
    }

    // 2) SEPARATOR (col 12)
    for (uint8_t y = 0; y < kRows; ++y) {
        DisplayManager.drawPixel(kSeparatorCol, y, COLOR_BLACK, false);
    }

    // 3) FORECAST RIBBON (cols 13..20) using dimmer colors and 1-min steps
    if (!readings.empty()) {
        const uint16_t forecastSteps = kForecastCols * kRows;
        auto fcast = makeForecastSeries(readings.back(), forecastSteps);
        // convert to values vector the same shape as history (bottom->top per column)
        // already minute steps; just draw it:
        drawVerticalRibbon(/*start*/ kForecastStartCol, /*cols*/ kForecastCols, fcast, /*dimmed*/ true);
    }

    // 4) Optionally print the current value on the far right, respecting “old data” color used
    // elsewhere.
    const auto last = readings.back();
    String readingToDisplay =
        SettingsManager.settings.bg_units == BG_UNIT::MGDL ? String(last.sgv) : ([&]() {
            char buf[10];
            sprintf(buf, "%.1f", round((float)last.sgv / 1.8f) / 10.0f);
            return String(buf);
        })();
    if (dataIsOld) {
        DisplayManager.setTextColor(BG_COLOR_OLD);
    } else {
        // Reuse standard coloring logic from text faces
        auto level = bgDisplayManager.getGlucoseIntervals().getBGLevel(last.sgv);
        uint16_t color = (level == BG_LEVEL::NORMAL) ? BG_COLOR_NORMAL
                         : (level == BG_LEVEL::WARNING_LOW || level == BG_LEVEL::WARNING_HIGH)
                             ? BG_COLOR_WARNING
                             : BG_COLOR_URGENT;
        DisplayManager.setTextColor(color);
    }
    DisplayManager.setFont(FONT_TYPE::MEDIUM);
    DisplayManager.printText(33, 6, readingToDisplay.c_str(), TEXT_ALIGNMENT::RIGHT, 2);

    DisplayManager.update();
}

void BGDisplayFaceRasterForecast::showNoData() const {
    DisplayManager.clearMatrix();
    DisplayManager.setTextColor(COLOR_GRAY);
    DisplayManager.printText(0, 6, "No data", TEXT_ALIGNMENT::CENTER, 0);
}
