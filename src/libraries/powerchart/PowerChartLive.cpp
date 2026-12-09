// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include "PowerChartLive.h"

#include "ui_QEPMChartLive.h"

PowerChartLive::PowerChartLive
(
	QWidget* parent
) :
	QEPMChartLive(parent)
{
	_ui->_yLabel->setRotation(90.0);
	setYTitle("Power (mW)");
}

QString PowerChartLive::generateHoveredText(const QPointF &logicalValues)
{
	return QString("Time: %1 s, Power: %2 mW").arg(static_cast<double>(logicalValues.x()), 0, 'f', 2).arg(static_cast<double>(logicalValues.y()), 0, 'f', 2);
}
