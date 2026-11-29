#pragma once

#include "QmlUITestBase.h"

class ExclusionZoneReviewPageUITest : public QmlUITestBase
{
    Q_OBJECT

private slots:
    void _importMessages();
    void _pushMessages();

private:
    void _openReviewPage();
};
