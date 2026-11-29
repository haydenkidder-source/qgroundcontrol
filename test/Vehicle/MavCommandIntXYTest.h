#pragma once

#include "BaseClasses/VehicleTest.h"

class MavCommandIntXYTest : public VehicleTestNoInitialConnect
{
    Q_OBJECT

public:
    explicit MavCommandIntXYTest(QObject* parent = nullptr)
        : VehicleTestNoInitialConnect(parent)
    {
        setAutopilotType(MAV_AUTOPILOT_INVALID);
    }

private slots:
    void _encodesXY_data();
    void _encodesXY();
};
