#ifndef EPMDEVICEMODEL_H
#define EPMDEVICEMODEL_H

// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include "EPMScopePreferences.h"

// EPMLib
#include "EPMDevice.h"
#include "EPMProject.h"
#include "RecordingInferface.h"

// PowerChart
#include "CurrentChartLive.h"
#include "PowerChartLive.h"
#include "VoltageChartLive.h"

// UILib
#include <EPMChannelTable.h>

// Qt
#include <QElapsedTimer>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QMutex>
#include <QSet>
#include <QSharedPointer>
#include <QTabWidget>
#include <QVector>

const QByteArray kTabIndex("TabIndex");

class EPMDeviceModel;

// Live recorder for one opened device. recordData() carries no device identity,
// so each device gets its own adapter that tags its samples with a device slot.
class DeviceLiveRecorder :
	public RecordingInterface
{
public:
	DeviceLiveRecorder(EPMDeviceModel* model, quint32 deviceSlot) :
		_model(model),
		_deviceSlot(deviceSlot)
	{
	}

	bool startRecording() override { return true; }
	void stopRecording() override {}
	void recordData(MicroEpmChannelData* channelData, quint32 sampleCount) override;

private:
	EPMDeviceModel*		_model{Q_NULLPTR};
	quint32				_deviceSlot{0};
};

class EPMDeviceModel : public QObject
{
	Q_OBJECT

public:
	EPMDeviceModel(EPMScopePreferences* preferences = Q_NULLPTR);

	void setCurrentChart(CurrentChartLive* currChart);
	void setVoltageChart(VoltageChartLive* voltChart);
	void setPowerChart(PowerChartLive* powerChart);

	void updateDeviceModel();
	quint8 deviceCount();

	EPMDevices availableDevices();

	EPMDevices openedDevices();
	void openDevice(EPMDevice epmDevice);

	int count();

	QHBoxLayout* layout(QGroupBox* parent, EPMDevice epmDevice = NULL);
	void setLayout(QHBoxLayout* hbl, EPMDevice epmDevice);
	void removeLayout(QHBoxLayout* hbl);
	EPMDevice getDeviceForLayout(QHBoxLayout* hbl);

	QWidget* tableWidget(QTabWidget* parent, EPMDevice epmDevice = NULL);
	void setTableWidget(QWidget* wgt, EPMProject epmProject);
	void removeTableWidget(QWidget* wgt);

	void record(quint32 deviceSlot, MicroEpmChannelData *channelData, quint32 sampleCount);

	// Point each opened device at its own live recorder (slot = index in openedDevices())
	void attachLiveRecorders();
	void detachLiveRecorders();

	void startRecord();
	void stopRecord();

	void setHardwareTrigger(bool enabled);

signals:
	void scanDevices();
	void recordState(bool state);

private slots:
	void onPropsBtnClicked();
	void onDeviceIndexChanged(int index);
	void onPlatformIndexChanged(int index);

private:
	void addDevice(EPMDevice epmDevice);
	void removeDevice(EPMDevice epmDevice);
	void closeDevice(EPMDevice epmDevice);
	void removeAllDevices();

	bool loadPlatformFile(EPMProject epmProject, const QString& platformFile);

	QHBoxLayout* createLayout(QGroupBox *parent);
	QWidget* createTable(QTabWidget *parent);

	void resetPowerState();
	void restoreForcedChannels();
	bool updatePower(quint32 deviceSlot, quint32 channelType, quint32 channel, double value, quint32 timeStamp);

	static quint64 powerKey(quint32 deviceSlot, quint32 channel)
	{
		return (static_cast<quint64>(deviceSlot) << 32) | channel;
	}

	// Live data diagnostics; caller must hold _statsMutex
	void resetLiveStats();
	void logLiveStats(bool final);

	struct LiveStats
	{
		quint64 batches{0};
		quint64 current{0};
		quint64 voltage{0};
		quint64 other{0};		// GPIO and any non I/V type
		quint64 invalid{0};		// infinite physical value
		quint64 dropped{0};		// channel number out of range or no chart
		quint64 power{0};		// power points emitted
	};

	EPMDevices									_openDevices{Q_NULLPTR};
	EPMDevices									_epmDevices;

	EPMProject									_epmProject{Q_NULLPTR};
	EPMScopePreferences*						_preferences;

	QMap<QHBoxLayout*, EPMDevice>				_layoutMap;
	QMap<QWidget*, EPMProject>					_tableMap;

	bool										_hwTrigEnabled{false};

	QIcon										_propsIcon;

	int											_counter{0};
	bool										_recording{false};

	CurrentChartLive*							_currentChart{Q_NULLPTR};
	VoltageChartLive*							_voltageChart{Q_NULLPTR};
	PowerChartLive*								_powerChart{Q_NULLPTR};

	// Power selection per channel table, keyed by the voltage channel hash of each pair
	QHash<QWidget*, QSet<HashType>>				_powerSelections;

	// Live power, keyed by powerKey(device slot, channel) so boards on the same config do not mix:
	// current channel key -> paired voltage channel key
	QHash<quint64, quint64>						_currentToVoltage;
	QSet<quint64>								_powerVoltageChannels;
	QHash<quint64, double>						_lastCurrent;		// mA, keyed by voltage channel key
	QHash<quint64, double>						_lastVoltage;		// V, keyed by voltage channel key
	QHash<quint64, quint8>						_pairFresh;			// bit 0: new current, bit 1: new voltage

	// One live recorder per opened device; kept alive until the next recording starts
	QList<QSharedPointer<DeviceLiveRecorder>>	_liveRecorders;

	// Channels switched on only so power could be computed; switched back off on stop
	QList<EPMChannel>							_forcedChannels;

	// record() runs on each device's acquire thread; this guards the power state and stats
	QMutex										_statsMutex;
	QElapsedTimer								_statsTimer;
	LiveStats									_statsTotal;
	LiveStats									_statsInterval;
	QHash<quint64, double>						_lastPower;			// mW, keyed by voltage channel key
};

#endif // EPMDEVICEMODEL_H
