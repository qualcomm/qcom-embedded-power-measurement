// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include "VoltageChartLive.h"

#include "ui_QEPMChartLive.h"

VoltageChartLive::VoltageChartLive
(
	QWidget* parent
) :
	QEPMChartLive(parent)
{
	_ui->_yLabel->setRotation(90.0);
	setYTitle("Voltage (V)");
}

QString VoltageChartLive::generateHoveredText(const QPointF &logicalValues)
{
	// Live voltage samples are scaled to volts before they are plotted (see EPMDeviceModel::record).
	return QString("Time: %1 s, Voltage: %2 V").arg(static_cast<double>(logicalValues.x()), 0, 'f', 2).arg(static_cast<double>(logicalValues.y()), 0, 'f', 4);
}
