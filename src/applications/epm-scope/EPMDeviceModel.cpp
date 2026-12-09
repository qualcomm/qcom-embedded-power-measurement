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
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>

const QByteArray kDefaultPropsTip(QByteArrayLiteral("Scan & select device to view properties"));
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

void EPMDeviceModel::resetPowerState()
{
	_currentToVoltage.clear();
	_powerVoltageChannels.clear();
	_lastCurrent.fill(0.0, MAX_NUM_ADC_CHANNELS);
	_lastVoltage.fill(0.0, MAX_NUM_ADC_CHANNELS);
	_pairFresh.fill(0, MAX_NUM_ADC_CHANNELS);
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

void EPMDeviceModel::updatePower
(
	quint32 channelType,
	quint32 channel,
	double value,
	quint32 timeStamp
)
{
	if (_powerChart == Q_NULLPTR || _powerVoltageChannels.isEmpty())
		return;

	quint32 voltageChannel{0};

	if (channelType == MICRO_EPM_CHANNEL_TYPE_CURRENT)
	{
		auto pair = _currentToVoltage.constFind(channel);
		if (pair == _currentToVoltage.constEnd())
			return;

		voltageChannel = pair.value();
		_lastCurrent[voltageChannel] = value;
		_pairFresh[voltageChannel] |= 0x1;
	}
	else if (channelType == MICRO_EPM_CHANNEL_TYPE_VOLTAGE)
	{
		if (_powerVoltageChannels.contains(channel) == false)
			return;

		voltageChannel = channel;
		_lastVoltage[voltageChannel] = value;
		_pairFresh[voltageChannel] |= 0x2;
	}
	else
	{
		return;
	}

	// Current and voltage of a pair arrive as separate samples. Emit one power
	// point once both have a fresh value: P(mW) = I(mA) * V(V).
	if (_pairFresh[voltageChannel] == 0x3)
	{
		_pairFresh[voltageChannel] = 0;
		_powerChart->logSample(voltageChannel, _lastCurrent[voltageChannel] * _lastVoltage[voltageChannel], timeStamp);
	}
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

void EPMDeviceModel::record(MicroEpmChannelData* channelData, quint32 sampleCount)
{
	if (sampleCount > 0)
	{
		MicroEpmChannelData* pSample;

		for (auto uSampleIdx: range(sampleCount))
		{
			pSample = &channelData[uSampleIdx];

			if (std::isinf(pSample->_physicalValue) == false)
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
							QEPMChartLive->logSample(channel, value, pSample->_timeStamp);
							updatePower(pSample->_channelType, channel, value, pSample->_timeStamp);
						}
					}
				}
			}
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

	resetPowerState();
	restoreForcedChannels();

	const QString timeStamp = createFilenameTimeStamp();
	QSet<QString> usedFolders;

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
									_currentChart->addLineSeries(currentChannel);

								if (voltageChannel.isNull() == false && voltageChannel->active())
									_voltageChart->addLineSeries(voltageChannel);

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
										if (currentChannel->active() == false)
										{
											currentChannel->setActive(true);
											_forcedChannels.append(currentChannel);
										}

										if (voltageChannel->active() == false)
										{
											voltageChannel->setActive(true);
											_forcedChannels.append(voltageChannel);
										}

										_currentToVoltage.insert(iChannel, vChannel);
										_powerVoltageChannels.insert(vChannel);
										_powerChart->addLineSeries(voltageChannel);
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
								epmProject->startAcquire();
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

		restoreForcedChannels();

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
