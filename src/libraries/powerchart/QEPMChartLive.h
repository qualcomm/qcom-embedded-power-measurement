#ifndef QEPMCHARTLIVE_H
#define QEPMCHARTLIVE_H
// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

// Powerchart
#include "LineSeriesModelLive.h"

// libEPM
#include "EPMChannel.h"

// Qt
#include <QHash>
#include <QMap>
#include <QWidget>

class QwtPlot;
class QwtPlotCurve;
class QwtPlotGrid;

#include "PowerChart_global.h"

class Ui_QEPMChartLiveClass;

class POWERCHART_EXPORT QEPMChartLive :
	public QWidget
{
Q_OBJECT

public:
	QEPMChartLive(QWidget* parent = Q_NULLPTR);
	virtual ~QEPMChartLive();

	void clearLineSeries();

	void setDuration(qreal seconds);
	void addLineSeries(EPMChannel epmChannel);
	// Live series for one device. Several devices on the same platform config share
	// channel names and numbers, so the device slot keeps their series apart.
	void addLineSeries(EPMChannel epmChannel, quint32 deviceSlot);

	void setGraphBackground(const QColor& backgroundColor);

	void setXTitle(const QString& title);
	void setYTitle(const QString& title);

	void setXAxis(int major, int minor);
	void setXRange(qreal min, qreal max);

	void setYAxis(int major, int minor);
	void setYRange(qreal min, qreal max);

	void setAxisFont(const QFont& font);

	void setTitleFont(const QFont& font);

	void setTitleColor(const QColor& color);

	void setSeriesState(uint seriesHash, bool state);

	void calculateRange(qreal& min, qreal& max);

	void setCursorLines(qreal min, qreal max);

	QPointF invTransform(const QPoint& invMe);
	QPoint transform(const QPointF& transformMe);

	void replot();

	void logSample(uint channel, double dbPhysical, quint32 uRawTimestamp);
	void logSample(quint32 deviceSlot, uint channel, double dbPhysical, quint32 uRawTimestamp);

signals:
	void hoveredCoordChange(const QString& coordText);

protected:
	bool eventFilter(QObject* obj, QEvent* event) override;

	virtual QString generateHoveredText(const QPointF& logicalValues) = 0;

	void recalulateAxis();

	Ui_QEPMChartLiveClass*	_ui{Q_NULLPTR};
	LineSeriesModelLive			_lineSeriesModel;
	QHash<quint64, LineModelEntryLive>	_seriesByDeviceChannel;	// (slot << 32 | channel) -> series
	qreal						_duration{0.};
	QwtPlotGrid*				_plotGrid{Q_NULLPTR};
};

#endif // QEPMCHART_H
