#ifndef MODBEE_MPPT_LOG_H
#define MODBEE_MPPT_LOG_H

#include <ArduinoJson.h>
#include <LittleFS.h>
#include "ModbeeMpptAPI.h"

#define MODBEE_STATS_FILE "/data/mppt_stats.json"

struct ModbeeMpptStats {
    double vin1TotalEnergyWh = 0.0;
    float vin1PeakPower = 0.0f;
    double vin2TotalEnergyWh = 0.0;
    float vin2PeakPower = 0.0f;
    double vbusTotalEnergyWh = 0.0;
    float vbusPeakPower = 0.0f;
    double batteryTotalEnergyWh = 0.0;
    float batteryPeakPower = 0.0f;
    float batteryPeakChargeAmps = 0.0f;
    float batteryPeakDischargeAmps = 0.0f;
    double batteryAmpHoursCharge = 0.0;
    double batteryAmpHoursDischarge = 0.0;
    float batteryPeakDischargePower = 0.0f;
    double batteryWattHoursDischarge = 0.0;
    double systemTotalEnergyWh = 0.0;
    float systemPeakPower = 0.0f;
};

class ModbeeMpptLog {
public:
    ModbeeMpptLog(ModbeeMpptAPI* api);
    bool begin();
    void loadStatsToAPI();
    void saveStatsFromAPI();
    void resetStatsAndAPI();
    bool resetStats();
    bool loadStats(ModbeeMpptStats& stats);
    bool saveStats(const ModbeeMpptStats& stats);
private:
    ModbeeMpptAPI* _api;
    unsigned long _lastSaveMs = 0;
    const unsigned long _saveIntervalMs = 300000; // 5 minutes
};

#endif // MODBEE_MPPT_LOG_H
