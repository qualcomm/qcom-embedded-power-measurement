// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause

#include "EPMDeviceModel.h"

// QCommonConsole
#include "ApplicationEnhancements.h"
#include "DevicePropertiesDialog.h"
#include "Range.h"

// PowerChart
#include "QEPMChartLive.h"

// Qt
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QMessageBox>
#include <QMutexLocker>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

const QByteArray kDefaultPropsTip(QByteArrayLiteral("Scan & select device to view properties"));
const qint64 kLiveStatsIntervalMs(5000);
const QByteArray kDefaultDeviceSelection(QByteArrayLiteral("<scan to update list>"));
const QByteArray kDefaultPlatformSelection(QByteArrayLiteral("<choose configuration>"));
const QByteArray kModelId(QByteArrayLiteral("Id"));
const int kDefaultDeviceIndex(0);

namespace
{
	// Results folder for one device. createFilenameTimeStamp() has one-second
	// resolution and every device is started in the same pass, so two boards
	// on the same platform configuration used to get the same folder. The
	// serial number keeps the folders apart, and a numeric suffix resolves
	// any remaining clash (folder already used in this pass or on disk).
	QString uniqueResultsFolder
	(
		const QString& outputPath,
		const QString& target,
		const QString& serialNumber,
		const QString& timeStamp,
		QSet<QString>& usedFolders
	)
	{
		static const QRegularExpression kUnsafeChars(QStringLiteral("[^A-Za-z0-9_-]"));

		QString safeSerial = serialNumber;
		safeSerial.replace(kUnsafeChars, QStringLiteral("_"));

		QString folderName = target;
		if (safeSerial.isEmpty() == false)
			folderName += QStringLiteral("_") + safeSerial;
		folderName += timeStamp;

		const QString base = QDir::cleanPath(outputPath + QDir::separator() + folderName);
		QString candidate = base;
		int suffix{2};

		while (usedFolders.contains(candidate) || QDir(candidate).exists())
			candidate = base + QString("_%1").arg(suffix++);

		usedFolders.insert(candidate);

		return candidate;
	}
}

EPMDeviceModel::EPMDeviceModel(EPMScopePreferences *preferences)
{
	_propsIcon.addFile(QString::fromUtf8(":/Properties.png"), QSize(), QIcon::Mode::Normal, QIcon::State::Off);

	_preferences = preferences;

	_epmProject = EPMProject(new _EPMProject(_preferences));
	_epmProject->setPlatformPath(_preferences->platformPath());
}

void EPMDeviceModel::setCurrentChart(CurrentChartLive *currChart)
{
	_currentChart = currChart;
}

void EPMDeviceModel::setVoltageChart(VoltageChartLive *voltChart)
{
	_voltageChart = voltChart;
}

void EPMDeviceModel::setPowerChart(PowerChartLive *powerChart)
{
	_powerChart = powerChart;
}

void DeviceLiveRecorder::recordData(MicroEpmChannelData* channelData, quint32 sampleCount)
{
	if (_model != Q_NULLPTR)
		_model->record(_deviceSlot, channelData, sampleCount);
}

void EPMDeviceModel::attachLiveRecorders()
{
	// The previous recording has stopped, so its recorders are no longer referenced
	_liveRecorders.clear();

	quint32 slot{0};
	for (auto& device : _openDevices)
	{
		if (device.isNull() == false)
		{
			QSharedPointer<DeviceLiveRecorder> recorder(new DeviceLiveRecorder(this, slot));
			_liveRecorders.append(recorder);
			device->setLiveRecorder(recorder.data());
		}

		slot++;
	}
}

void EPMDeviceModel::detachLiveRecorders()
{
	for (auto& device : _openDevices)
	{
		if (device.isNull() == false)
			device->removeLiveRecorder();
	}
}

void EPMDeviceModel::resetPowerState()
{
	_currentToVoltage.clear();
	_powerVoltageChannels.clear();
	_lastCurrent.clear();
	_lastVoltage.clear();
	_lastPower.clear();
	_pairFresh.clear();
}

void EPMDeviceModel::resetLiveStats()
{
	_statsTotal = LiveStats();
	_statsInterval = LiveStats();
	_statsTimer.start();
}

void EPMDeviceModel::logLiveStats(bool final)
{
	const LiveStats& stats = final ? _statsTotal : _statsInterval;

	QString line = QString("Scope live %1: batches=%2 current=%3 voltage=%4 other=%5 invalid=%6 dropped=%7 power=%8")
		.arg(final ? QStringLiteral("total") : QString("last %1 ms").arg(_statsTimer.elapsed()))
		.arg(stats.batches).arg(stats.current).arg(stats.voltage).arg(stats.other)
		.arg(stats.invalid).arg(stats.dropped).arg(stats.power);

	if (_powerVoltageChannels.isEmpty() == false)
	{
		QList<quint64> keys = _powerVoltageChannels.values();
		std::sort(keys.begin(), keys.end());

		// Log the inputs next to the product so P = I(mA) * V(V) can be checked from the log alone.
		line += QStringLiteral(" lastP(mW):");
		for (quint64 vKey : keys)
		{
			const quint32 slot = static_cast<quint32>(vKey >> 32);
			const quint32 vChannel = static_cast<quint32>(vKey & 0xFFFFFFFFu);

			line += QString(" dev%1/ch%2=%3 (I=%4 mA, V=%5 V)").arg(slot).arg(vChannel)
				.arg(_lastPower.value(vKey), 0, 'f', 3)
				.arg(_lastCurrent.value(vKey), 0, 'f', 4)
				.arg(_lastVoltage.value(vKey), 0, 'f', 4);
		}
	}

	AppCore::writeToApplicationLogLine(line);
}

void EPMDeviceModel::restoreForcedChannels()
{
	for (auto& channel : _forcedChannels)
	{
		if (channel.isNull() == false)
			channel->setActive(false);
	}

	_forcedChannels.clear();
}

bool EPMDeviceModel::updatePower
(
	quint32 deviceSlot,
	quint32 channelType,
	quint32 channel,
	double value,
	quint32 timeStamp
)
{
	if (_powerChart == Q_NULLPTR || _powerVoltageChannels.isEmpty())
		return false;

	const quint64 key = powerKey(deviceSlot, channel);
	quint64 voltageKey{0};

	if (channelType == MICRO_EPM_CHANNEL_TYPE_CURRENT)
	{
		auto pair = _currentToVoltage.constFind(key);
		if (pair == _currentToVoltage.constEnd())
			return false;

		voltageKey = pair.value();
		_lastCurrent[voltageKey] = value;
		_pairFresh[voltageKey] |= 0x1;
	}
	else if (channelType == MICRO_EPM_CHANNEL_TYPE_VOLTAGE)
	{
		if (_powerVoltageChannels.contains(key) == false)
			return false;

		voltageKey = key;
		_lastVoltage[voltageKey] = value;
		_pairFresh[voltageKey] |= 0x2;
	}
	else
	{
		return false;
	}

	// Current and voltage of a pair arrive as separate samples. Emit one power
	// point once both have a fresh value: P(mW) = I(mA) * V(V).
	if (_pairFresh.value(voltageKey) == 0x3)
	{
		_pairFresh[voltageKey] = 0;

		const double power = _lastCurrent.value(voltageKey) * _lastVoltage.value(voltageKey);
		_lastPower[voltageKey] = power;
		_powerChart->logSample(deviceSlot, static_cast<quint32>(voltageKey & 0xFFFFFFFFu), power, timeStamp);

		return true;
	}

	return false;
}

void EPMDeviceModel::updateDeviceModel()
{
	removeAllDevices();

	_EPMDevice::updateDeviceList();
	quint32 devicecount = _EPMDevice::deviceCount();

	for (auto deviceIndex: range(devicecount))
	{
		EPMDevice epmDevice = _EPMDevice::device(deviceIndex);
		addDevice(epmDevice);
	}

	for (auto& hbl : _layoutMap.keys())
	{
		int cnt = hbl->count();

		if (cnt > 2)
		{
			QLayoutItem* li = hbl->itemAt(1);

			if (li != Q_NULLPTR)
			{
				QComboBox* cb = qobject_cast<QComboBox*>(li->widget());

				cb->blockSignals(true);

				cb->clear();
				cb->addItem(kDefaultDeviceSelection);
				cb->setCurrentIndex(kDefaultDeviceIndex);

				for (auto& epmDevice: _epmDevices)
					cb->addItem(epmDevice->getSerialNumber());

				cb->blockSignals(false);

				li = hbl->itemAt(0);

				if (li != Q_NULLPTR)
				{
					QPushButton* pb = qobject_cast<QPushButton*>(li->widget());

					if (pb != Q_NULLPTR)
						pb->setEnabled(false);
				}
			}
		}
	}
}

quint8 EPMDeviceModel::deviceCount()
{
	return _epmDevices.count();
}

EPMDevices EPMDeviceModel::availableDevices()
{
	EPMDevices result;

	for (auto& epmDevice : _epmDevices)
	{
		if (_openDevices.contains(epmDevice) == false)
			result.append(epmDevice);
	}

	return result;
}

EPMDevices EPMDeviceModel::openedDevices()
{
	return _openDevices;
}

void EPMDeviceModel::addDevice(EPMDevice epmDevice)
{
	if (epmDevice.isNull() == false)
	{
		if (_epmDevices.contains(epmDevice) == false)
			_epmDevices.append(epmDevice);
	}
}

void EPMDeviceModel::removeDevice(EPMDevice epmDevice)
{
	if (epmDevice.isNull() == false)
	{
		if (_epmDevices.contains(epmDevice) == true)
		{
			if (epmDevice->_connected == true)
				epmDevice->close();

			_epmDevices.removeAll(epmDevice);
		}
	}
}

void EPMDeviceModel::closeDevice(EPMDevice epmDevice)
{
	if (epmDevice.isNull() == false)
	{
		if (_openDevices.contains(epmDevice) == true)
		{
			if (epmDevice->_connected == true)
				epmDevice->close();

			_openDevices.removeAll(epmDevice);
		}
	}
}

void EPMDeviceModel::removeAllDevices()
{
	for (auto& epmDevice : _epmDevices)
	{
		if (epmDevice->_connected == true)
			epmDevice->close();
	}

	_epmDevices.clear();
	_openDevices.clear();
}

QHBoxLayout* EPMDeviceModel::createLayout(QGroupBox* parent)
{
	QHBoxLayout* deviceLayout = new QHBoxLayout();

	QPushButton* propsBtn = new QPushButton(parent);
	QComboBox* deviceComboBox = new QComboBox(parent);
	QComboBox* platformComboBox = new QComboBox(parent);

	QSizePolicy propBtnSize(QSizePolicy::Policy::Fixed, QSizePolicy::Policy::Fixed);

	propsBtn->setSizePolicy(propBtnSize);
	propsBtn->setIcon(_propsIcon);

	propsBtn->setToolTip(kDefaultPropsTip);
	propsBtn->setEnabled(false);

	_counter++;

	// Add platforms
	platformComboBox->addItem(kDefaultPlatformSelection);
	quint32 platformCount =	_epmProject->getPlatformCount();
	for (const auto& platformIndex: range(platformCount))
	{
		QString platformName, platformPath;

		bool status = _epmProject->getPlatform(platformIndex, platformName, platformPath);

		if (status == true)
			platformComboBox->addItem(platformName, platformPath);
	}

	// Add devices
	deviceComboBox->addItem(kDefaultDeviceSelection);
	for (auto& epmDevice: _epmDevices)
	{
		if (_openDevices.contains(epmDevice) == false)
			deviceComboBox->addItem(epmDevice->getSerialNumber());
	}

	deviceLayout->addWidget(propsBtn);
	deviceLayout->addWidget(deviceComboBox);
	deviceLayout->addWidget(platformComboBox);

	deviceLayout->setProperty(kModelId, _counter);
	propsBtn->setProperty(kModelId, _counter);
	deviceComboBox->setProperty(kModelId, _counter);
	platformComboBox->setProperty(kModelId, _counter);

	connect(propsBtn, &QPushButton::clicked, this, &EPMDeviceModel::onPropsBtnClicked);
	connect(deviceComboBox, &QComboBox::currentIndexChanged, this, &EPMDeviceModel::onDeviceIndexChanged);
	connect(platformComboBox, &QComboBox::currentIndexChanged, this, &EPMDeviceModel::onPlatformIndexChanged);

	return deviceLayout;
}

QWidget* EPMDeviceModel::createTable(QTabWidget *parent)
{
	QWidget* wgt = new QWidget();

	if (wgt != Q_NULLPTR)
	{
		wgt->setProperty(kModelId, _counter);

		QHBoxLayout* hl = new QHBoxLayout(wgt);

		EPMChannelTable* ct = new EPMChannelTable(wgt);
		ct->setColumns(EPMChannelTable::TypeColumnVisible | EPMChannelTable::CurrentColumnVisible |
			EPMChannelTable::VoltageColumnVisible | EPMChannelTable::PowerColumnVisible);

		connect(ct, &EPMChannelTable::powerCheckChanged, this, [this, wgt](bool newState, HashType channelHash, HashType)
		{
			if (newState)
				_powerSelections[wgt].insert(channelHash);
			else
				_powerSelections[wgt].remove(channelHash);
		});

		EPMProject epmProject = EPMProject(new _EPMProject(_preferences));
		epmProject->setPlatformPath(_preferences->platformPath());

		epmProject->getPlatformCount();

		ct->setEPMProject(epmProject);
		setTableWidget(wgt, epmProject);

		hl->addWidget(ct);
	}

	return wgt;
}

void EPMDeviceModel::openDevice(EPMDevice epmDevice)
{
	// Re-check if device has been opened else-where
	_EPMDevice::updateDeviceList();

	/*
	 * 1. Open an un-opened device
	 * 2. Open a device that's already open
	 *		a. Opened device has layout -- block open
	 *		b. Opened device does not have layout -- pass thru
	 */

	QString serialNumber = epmDevice->getSerialNumber();
	EPMDevice device = _EPMDevice::deviceByName(serialNumber);

	QString connStatus = device->connectionStatus();

	AppCore::writeToApplicationLogLine("Open status for device with serial number " + serialNumber + ": " + connStatus);

	if (connStatus.isEmpty() == true)
	{
		if (_openDevices.contains(epmDevice) == true)
		{
			EPMDevices devices = _layoutMap.values();

			if (devices.contains(epmDevice) == true)
			{
				QMessageBox::critical(_currentChart->window(), "EPM device already selected", "You're trying to add a device that is already added. "
										"Please review your selection and try again.");

				emit scanDevices();
			}
		}
		else if (_epmDevices.contains(epmDevice) == true)
		{
			try
			{
				epmDevice->open();

				if (epmDevice->_connected == true)
					_openDevices.append(epmDevice);
			}
			catch(EPMException& e)
			{
				QMessageBox::critical(_currentChart->window(), "EPM device is not available", "The EPM device you're trying to connect to is "
																		   "disconnected or in use. Please reconnect the EPM device to the host and scan for devices. Error: " + QString(e.what()));

				emit scanDevices();
			}
		}
	}
	else
	{
		QMessageBox::critical(_currentChart->window(), "EPM device is not available", "The EPM device you're trying to connect to is "
								"disconnected or in use. Please reconnect the EPM device to the host and scan for devices. Error: " + connStatus);

		emit scanDevices();
	}
}

int EPMDeviceModel::count()
{
	int lsize = _layoutMap.size();
	int tsize = _tableMap.size();

	if (lsize != tsize)
		AppCore::writeToApplicationLogLine("Layout and table counts are out of sync. Please report this through GitHub Issues.");

	return _layoutMap.size();
}

QHBoxLayout* EPMDeviceModel::layout(QGroupBox* parent, EPMDevice epmDevice)
{
	Q_ASSERT(parent != Q_NULLPTR);

	QHBoxLayout* hbl = createLayout(parent);
	_layoutMap.insert(hbl, Q_NULLPTR);

	return hbl;
}

void EPMDeviceModel::setLayout(QHBoxLayout *hbl, EPMDevice epmDevice)
{
	Q_ASSERT(hbl != Q_NULLPTR);

	if (epmDevice != Q_NULLPTR)
	{
		_layoutMap[hbl] = epmDevice;

		for (int idx : range(hbl->count()))
		{
			QLayoutItem* li = hbl->itemAt(idx);
			if (li != Q_NULLPTR)
			{
				QWidget* w = li->widget();
				if (w != Q_NULLPTR)
				{
					QPushButton* btn = qobject_cast<QPushButton*>(w);
					if (btn != Q_NULLPTR)
					{
						btn->setEnabled(true);
						break;
					}
				}
			}
		}
	}
}

void EPMDeviceModel::removeLayout(QHBoxLayout *hbl)
{
	if (_layoutMap.contains(hbl) == true)
		_layoutMap.remove(hbl);

	_counter--;
}

EPMDevice EPMDeviceModel::getDeviceForLayout(QHBoxLayout *hbl)
{
	if (_layoutMap.contains(hbl))
		return _layoutMap.value(hbl);
	
	return Q_NULLPTR;
}

QWidget* EPMDeviceModel::tableWidget(QTabWidget *parent, EPMDevice epmDevice)
{
	Q_ASSERT(parent != Q_NULLPTR);

	return createTable(parent);
}

void EPMDeviceModel::setTableWidget(QWidget *wgt, EPMProject epmProject)
{
	Q_ASSERT(wgt != Q_NULLPTR);
	_tableMap[wgt] = epmProject;
}

void EPMDeviceModel::removeTableWidget(QWidget *wgt)
{
	if (_tableMap.contains(wgt) == true)
		_tableMap.remove(wgt);

	_powerSelections.remove(wgt);
}

void EPMDeviceModel::record(quint32 deviceSlot, MicroEpmChannelData* channelData, quint32 sampleCount)
{
	if (sampleCount > 0)
	{
		MicroEpmChannelData* pSample;

		// One lock per batch; several devices can call this from their own acquire threads
		QMutexLocker locker(&_statsMutex);

		_statsTotal.batches++;
		_statsInterval.batches++;

		if (_statsTotal.batches == 1)
			AppCore::writeToApplicationLogLine(QString("Scope live: first batch received, %1 samples").arg(sampleCount));

		LiveStats batch;

		for (auto uSampleIdx: range(sampleCount))
		{
			pSample = &channelData[uSampleIdx];

			if (pSample->_channelType == MICRO_EPM_CHANNEL_TYPE_CURRENT)
				batch.current++;
			else if (pSample->_channelType == MICRO_EPM_CHANNEL_TYPE_VOLTAGE)
				batch.voltage++;
			else
				batch.other++;

			if (std::isinf(pSample->_physicalValue) == true)
			{
				batch.invalid++;
			}
			else
			{
				double value = pSample->_physicalValue;

				if (pSample->_channelType == MICRO_EPM_CHANNEL_TYPE_CURRENT ||
					pSample->_channelType == MICRO_EPM_CHANNEL_TYPE_VOLTAGE)
				{
					QEPMChartLive* QEPMChartLive{Q_NULLPTR};

					switch (pSample->_channelType)
					{
					case MICRO_EPM_CHANNEL_TYPE_CURRENT:
						QEPMChartLive = _currentChart;
						break;

					case MICRO_EPM_CHANNEL_TYPE_VOLTAGE:
						QEPMChartLive = _voltageChart;
						value /= 1000.0;
						break;

					default:
						break;
					}

					if (QEPMChartLive != Q_NULLPTR)
					{
						quint32 channel = pSample->_channel;

						if (channel < MAX_NUM_ADC_CHANNELS)
						{
							QEPMChartLive->logSample(deviceSlot, channel, value, pSample->_timeStamp);
							if (updatePower(deviceSlot, pSample->_channelType, channel, value, pSample->_timeStamp))
								batch.power++;
						}
						else
						{
							batch.dropped++;
						}
					}
					else
					{
						batch.dropped++;
					}
				}
			}
		}

		for (LiveStats* stats : {&_statsTotal, &_statsInterval})
		{
			stats->current += batch.current;
			stats->voltage += batch.voltage;
			stats->other += batch.other;
			stats->invalid += batch.invalid;
			stats->dropped += batch.dropped;
			stats->power += batch.power;
		}

		if (_statsTimer.isValid() && _statsTimer.elapsed() >= kLiveStatsIntervalMs)
		{
			logLiveStats(false);
			_statsInterval = LiveStats();
			_statsTimer.restart();
		}
	}
}

void EPMDeviceModel::setHardwareTrigger(bool enabled)
{
	_hwTrigEnabled = enabled;
}

void EPMDeviceModel::startRecord()
{
	/*
	 * 1. Check if valid request
	 * 2. Set device in epmproject
	 * 3. Set recording interface in device
	 */

	bool validRequest{false};

	_recording = !_recording;

	{
		QMutexLocker locker(&_statsMutex);
		resetPowerState();
		resetLiveStats();
	}
	restoreForcedChannels();

	AppCore::writeToApplicationLogLine(QString("Scope record start: tables=%1 layouts=%2 openedDevices=%3 powerChart=%4")
		.arg(_tableMap.count()).arg(_layoutMap.count()).arg(_openDevices.count())
		.arg(_powerChart != Q_NULLPTR ? QStringLiteral("yes") : QStringLiteral("no")));

	if (_openDevices.isEmpty())
		AppCore::writeToApplicationLogLine("Scope record start: WARNING no opened devices, no live data will arrive");

	const QString timeStamp = createFilenameTimeStamp();
	QSet<QString> usedFolders;

	// Devices whose acquisition could not be started. Without this the window
	// stayed in "Recording" with an empty chart and the reason was only in the log.
	QStringList startFailures;

	for (auto& wgt : _tableMap.keys())
	{
		int wgtId = wgt->property(kModelId).toInt();
		EPMProject epmProject = _tableMap.value(wgt);
		EPMChannelTable* cht = wgt->findChild<EPMChannelTable*>();

		AppCore::writeToApplicationLog(QString("Starting Acquisition: %1\n").arg(epmProject->target()));
		AppCore::writeToApplicationLog(QString("   ") + QDateTime::currentDateTime().toString() + "\n");
		AppCore::writeToApplicationLog(QString("                       Label: %1\n").arg(epmProject->label()));
		AppCore::writeToApplicationLog(QString("                 Description: %1\n").arg(epmProject->description()));
		AppCore::writeToApplicationLog(QString("   Config File Channel Count: %1\n").arg(epmProject->channelCount()));

		if (_recording)
		{
			if (cht->checked(EPMChannelTable::eCurrentColumn) == true)
				validRequest = true;

			else if (cht->checked(EPMChannelTable::eVoltageColumn) == true)
				validRequest = true;

			else if (cht->checked(EPMChannelTable::ePowerColumn) == true)
				validRequest = true;

			emit recordState(_recording);

			for (auto& hbl : _layoutMap.keys())
			{
				int hblId = hbl->property(kModelId).toInt();
				if (hblId == wgtId)
				{
					EPMDevice device = _layoutMap.value(hbl);
					if (device.isNull() == false)
					{
						// Same slot numbering as attachLiveRecorders(): index in the opened device list
						const int openIndex = _openDevices.indexOf(device);
						const quint32 deviceSlot = openIndex < 0 ? 0u : static_cast<quint32>(openIndex);

						const QString resultsFolder = uniqueResultsFolder(_preferences->defaultOutputPath(),
							epmProject->target(), device->getSerialNumber(), timeStamp, usedFolders);

						epmProject->setTemporaryResultsDirectory(resultsFolder);
						AppCore::writeToApplicationLog(QString("               Results Folder: %1\n").arg(resultsFolder));

						// Only this device's project: each tab owns its own channels.
						if (epmProject.isNull() == false)
						{
							quint32 channelCount = epmProject->channelCount();
							for (auto channelIndex : range(channelCount))
							{
								EPMChannel currentChannel;
								EPMChannel voltageChannel;
								epmProject->getChannelPair(channelIndex, currentChannel, voltageChannel);

								if (currentChannel.isNull() == false && currentChannel->active())
									_currentChart->addLineSeries(currentChannel, deviceSlot);

								if (voltageChannel.isNull() == false && voltageChannel->active())
									_voltageChart->addLineSeries(voltageChannel, deviceSlot);

								// Power needs both channels of the pair sampled. Switch on
								// whichever one the user left off; it is not plotted on its own
								// chart because no series was added for it above.
								if (_powerChart != Q_NULLPTR && currentChannel.isNull() == false && voltageChannel.isNull() == false &&
									_powerSelections.value(wgt).contains(voltageChannel->channelHash()))
								{
									const quint32 iChannel = currentChannel->channel();
									const quint32 vChannel = voltageChannel->channel();

									if (iChannel < MAX_NUM_ADC_CHANNELS && vChannel < MAX_NUM_ADC_CHANNELS)
									{
										const bool forceI = currentChannel->active() == false;
										const bool forceV = voltageChannel->active() == false;

										if (forceI)
										{
											currentChannel->setActive(true);
											_forcedChannels.append(currentChannel);
										}

										if (forceV)
										{
											voltageChannel->setActive(true);
											_forcedChannels.append(voltageChannel);
										}

										{
											QMutexLocker locker(&_statsMutex);
											_currentToVoltage.insert(powerKey(deviceSlot, iChannel), powerKey(deviceSlot, vChannel));
											_powerVoltageChannels.insert(powerKey(deviceSlot, vChannel));
										}
										_powerChart->addLineSeries(voltageChannel, deviceSlot);

										AppCore::writeToApplicationLogLine(QString("Scope power pair: dev%1 %2 i=%3%4 v=%5%6")
											.arg(deviceSlot)
											.arg(voltageChannel->channelName())
											.arg(iChannel).arg(forceI ? QStringLiteral(" (forced on)") : QString())
											.arg(vChannel).arg(forceV ? QStringLiteral(" (forced on)") : QString()));
									}
									else
									{
										AppCore::writeToApplicationLogLine(QString("Scope power pair: %1 skipped, channel out of range i=%2 v=%3")
											.arg(voltageChannel->channelName()).arg(iChannel).arg(vChannel));
									}
								}
							}
						}

						try
						{
							if (_tableMap.count() > 0)
							{
								epmProject->setEPMDevice(device);
								epmProject->setHardwareTrigger(_hwTrigEnabled);
								if (epmProject->startAcquire() == false)
									startFailures << QString("%1: %2").arg(device->getSerialNumber(), epmProject->lastError());
							}
							else
							{
								QMessageBox::information(_currentChart->window(), "Invalid Selection", "At least one rail must be enabled.  Check a current or voltage checkbox and then click record.");
								_recording = false;

								emit recordState(_recording);
							}
						}
						catch (EPMException& epmException)
						{
							AppCore::writeToApplicationLog(QString("EPMException epmException: %1\n").arg(epmException.what()));
							startFailures << QString("%1: %2").arg(device->getSerialNumber(), QString(epmException.what()));
						}

						break;
					}
				}
			}
		}
	}

	if (validRequest == false)
	{
		QMessageBox::information(_currentChart->window(), "Invalid Selection", "At least one rail must be enabled.  Check a current or voltage checkbox and then click record.");
		_recording = false;

		emit recordState(_recording);
	}
	else if (_recording && startFailures.isEmpty() == false)
	{
		AppCore::writeToApplicationLogLine(QString("Scope record start: FAILED on %1 device(s), recording stopped: %2")
			.arg(startFailures.count()).arg(startFailures.join("; ")));

		// Stop everything so the window returns to a consistent idle state
		stopRecord();

		QString text = QString("Recording could not be started on:\n\n%1").arg(startFailures.join("\n"));
		if (_hwTrigEnabled)
			text += "\n\n\"Marker measurements\" is enabled. The firmware on this EPM board may not support markers. "
					"Untick \"Marker measurements\", close and reopen EPM Scope, then click Record again.";
		else
			text += "\n\nClose and reopen EPM Scope and try again. If it still fails, reconnect the EPM board.";
		text += QString("\n\nDetails are in the application log:\n%1").arg(AppCore::getAppCore()->currentAppLog());

		QMessageBox::warning(_currentChart->window(), "Recording Failed", text);
	}
}

void EPMDeviceModel::stopRecord()
{
	if (_recording)
	{
		_recording = false;
		emit recordState(_recording);

		for (auto& wgt : _tableMap.keys())
		{
			int wgtId = wgt->property(kModelId).toInt();
			EPMProject epmProject = _tableMap.value(wgt);
			EPMChannelTable* cht = wgt->findChild<EPMChannelTable*>();

			for (auto& hbl : _layoutMap.keys())
			{
				int hblId = hbl->property(kModelId).toInt();
				if (hblId == wgtId)
				{
					EPMDevice device = _layoutMap.value(hbl);
					if (device.isNull() == false)
					{
						epmProject->stopAcquire();
						AppCore::writeToApplicationLog(QString("   Acquisition Finished: %1\n").arg(epmProject->target()));
					}
				}
			}

			if (cht != Q_NULLPTR)
				cht->setEnabled(true);
		}

		const int forcedCount = _forcedChannels.count();
		restoreForcedChannels();

		{
			QMutexLocker locker(&_statsMutex);
			logLiveStats(true);

			if (_statsTotal.batches == 0)
				AppCore::writeToApplicationLogLine("Scope record stop: WARNING no live samples received from any device during this recording");
			else if (_powerVoltageChannels.isEmpty() == false && _statsTotal.power == 0)
				AppCore::writeToApplicationLogLine("Scope record stop: WARNING power was selected but no power points were computed");

			_statsTimer.invalidate();
		}

		AppCore::writeToApplicationLogLine(QString("Scope record stop: restored %1 forced channel(s)").arg(forcedCount));

		AppCore::writeToApplicationLog(QString("               End Time: %1\n") + QDateTime::currentDateTime().toString());

		AppCore::getAppCore()->setRunLogging(false);
	}
}

void EPMDeviceModel::onPropsBtnClicked()
{
	QPushButton* btn = qobject_cast<QPushButton*>(sender());
	if (btn != Q_NULLPTR)
	{
		int btnId = btn->property(kModelId).toInt();

		for (auto& hbl : _layoutMap.keys())
		{
			int hblId = hbl->property(kModelId).toInt();
			if (btnId == hblId)
			{
				EPMDevice device = _layoutMap.value(hbl);

				if (device != Q_NULLPTR)
				{
					DevicePropertiesDialog dpd(btn->window());
					dpd.setDevice(device);

					dpd.exec();
				}
				break;
			}
		}
	}
}

void EPMDeviceModel::onDeviceIndexChanged(int index)
{	
	QComboBox* cb = qobject_cast<QComboBox*>(sender());

	if (cb != Q_NULLPTR)
	{
		int cbId = cb->property(kModelId).toInt();
		QString serialNum = cb->currentText();

		for (auto& hbl : _layoutMap.keys())
		{
			int hblId = hbl->property(kModelId).toInt();

			if (cbId == hblId)
			{
				int cnt = hbl->count();
				if (cnt > 0)
				{
					QLayoutItem* li = hbl->itemAt(0);

					QPushButton* btn = qobject_cast<QPushButton*>(li->widget());

					if (btn != Q_NULLPTR)
					{
						if (index > kDefaultDeviceIndex)
						{
							btn->setEnabled(true);

							EPMDevice device = _EPMDevice::deviceByName(serialNum);
							openDevice(device);

							setLayout(hbl, device);
						}
						else
						{
							btn->setEnabled(false);

							closeDevice(_layoutMap.value(hbl));
							setLayout(hbl, NULL);
						}
					}
				}
				break;
			}
		}			
	}
}

void EPMDeviceModel::onPlatformIndexChanged(int index)
{
	QComboBox* cb = qobject_cast<QComboBox*>(sender());

	if (cb != Q_NULLPTR)
	{
		if (index > 0)
		{
			QString absoluteFilePath = cb->currentData().toString();

			int cbId = cb->property(kModelId).toInt();

			for (auto& wgt : _tableMap.keys())
			{
				int wgtId = wgt->property(kModelId).toInt();

				if (wgtId == cbId)
				{
					EPMProject epmProject = _tableMap.value(wgt);
					_powerSelections.remove(wgt);
					bool status = loadPlatformFile(epmProject, absoluteFilePath);

					if (status == true)
					{
						EPMChannelTable* ct = wgt->findChild<EPMChannelTable*>();
						if (ct != Q_NULLPTR)
						{
							ct->clearContents();
							ct->populateChannels();
						}
					}

					break;
				}
			}
		}
		else
		{
			int cbId = cb->property(kModelId).toInt();

			for (auto& wgt : _tableMap.keys())
			{
				int wgtId = wgt->property(kModelId).toInt();

				if (wgtId == cbId)
				{

					EPMChannelTable* ct = wgt->findChild<EPMChannelTable*>();
					if (ct != Q_NULLPTR)
						ct->clearContents();

					break;
				}
			}
		}
	}
}

bool  EPMDeviceModel::loadPlatformFile(EPMProject epmProject, const QString& platformFile)
{
	bool result{false};

	if (epmProject->loadPlatformConfigFile(platformFile) == true)
	{
		quint32 channelCount = epmProject->channelCount();

		// for scope, set the check boxes to an initial value of off
		for (auto channelIndex: range(channelCount))
		{
			EPMChannel currentChannel;
			EPMChannel voltageChannel;

			epmProject->getChannelPair(channelIndex, currentChannel, voltageChannel);

			if (currentChannel.isNull() == false)
				currentChannel->setActive(false);

			if (voltageChannel.isNull() == false)
				voltageChannel->setActive(false);
		}

		result = true;
	}

	return result;
}
