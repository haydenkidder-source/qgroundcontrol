#pragma once

#include "UnitTest.h"

class HeartbeatStateMergerTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _accept_data();
    void _accept();
    void _replay_data();
    void _replay();
};
