#ifndef POWERCHARTLIVE_H
#define POWERCHARTLIVE_H
// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include "QEPMChartLive.h"

#include "PowerChart_global.h"

// Live counterpart of PowerChart. Series are keyed by the voltage channel of
// each current/voltage pair, matching how the recorded power blocks are built.
class POWERCHART_EXPORT PowerChartLive :
	public QEPMChartLive
{
Q_OBJECT

public:
	PowerChartLive(QWidget* parent = Q_NULLPTR);

protected:
	QString generateHoveredText(const QPointF& logicalValues) override;
};

#endif // POWERCHARTLIVE_H
