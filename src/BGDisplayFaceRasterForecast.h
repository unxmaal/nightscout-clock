#ifndef BGDISPLAYFACERASTERFORECAST_H
#define BGDISPLAYFACERASTERFORECAST_H

#include <list>
#include <vector>

#include "BGDisplayFace.h"
#include "BGSource.h"

class BGDisplayFaceRasterForecast : public BGDisplayFace {
public:
    void showReadings(const std::list<GlucoseReading>& readings, bool dataIsOld = false) const override;
    void showNoData() const override;

private:
    // Drawing parameters
    static constexpr uint8_t kHistoryCols = 12;       // columns 0..11
    static constexpr uint8_t kSeparatorCol = 12;      // column 12 (black)
    static constexpr uint8_t kForecastStartCol = 13;  // columns 13..20
    static constexpr uint8_t kForecastCols = 8;       // adjust if you want more
    static constexpr uint8_t kRows = 8;               // 8-pixel tall panel
    static constexpr uint16_t kSecondsPerStep = 60;   // 1 minute per pixel step

    // Helpers
    uint16_t colorForValue(int sgv) const;
    uint16_t dim(uint16_t rgb565, uint8_t percent) const;
    int yForValue(int sgv) const;
    void drawVerticalRibbon(
        uint8_t startCol, uint8_t numCols, const std::vector<int>& values, uint8_t dimPct) const;

    std::vector<int> makeHistorySeries(const std::list<GlucoseReading>& readings, uint16_t steps) const;
    std::vector<int> makeForecastSeries(const GlucoseReading& last, uint8_t count) const;
};

#endif
