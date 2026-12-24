#include "Overlook.h"
#include "DataBridge.h"

namespace Overlook {

DataBridge::DataBridge() {
	spread_mean = 0;
	spread_count = 0;
	median_max = 0;
	median_min = 0;
	max_value = 0;
	min_value = 0;
}

DataBridge::~DataBridge() {
}

void DataBridge::Init() {
}

void DataBridge::Start() {
}

void DataBridge::RefreshFromHistory(bool use_internet_data) {
}

void DataBridge::RefreshFromInternet() {
}

void DataBridge::RefreshFromAskBid(bool init_round) {
}

void DataBridge::RefreshMedian() {
}

bool DataBridge::SyncData(int64 time, int& shift, double ask) {
	return false;
}

int DataBridge::GetChangeStep(int shift, int steps) {
	return 0;
}

double DataBridge::GetDigits() const {
	return 0;
}

void DataBridge::AddSpread(double a) {
}

void DataBridge::RefreshFromFasterTime() {
}

void DataBridge::RefreshFromFasterChange() {
}

void DataBridge::RefreshCurrency() {
}

void DataBridge::RefreshNet() {
}

void DataBridge::RefreshVolume() {
}

void DataBridge::RefreshVolumeFromFaster() {
}

}
