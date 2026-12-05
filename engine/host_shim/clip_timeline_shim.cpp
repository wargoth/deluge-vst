#include "model/clip/clip.h"
#include "model/timeline_counter.h"

TimelineCounter::TimelineCounter() = default;
TimelineCounter::~TimelineCounter() = default;

Clip::Clip(ClipType newType) : type(newType) {}
Clip::~Clip() = default;
bool Clip::isActiveOnOutput() {
	return false;
}
int32_t Clip::getLastProcessedPos() const {
	return 0;
}
uint32_t Clip::getLivePos() const {
	return 0;
}
int32_t Clip::getLoopLength() const {
	return 0;
}
bool Clip::isPlayingAutomationNow() const {
	return false;
}
bool Clip::backtrackingCouldLoopBackToEnd() const {
	return false;
}
int32_t Clip::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const*) const {
	return 0;
}
bool Clip::possiblyCloneForArrangementRecording(ModelStackWithTimelineCounter*) {
	return false;
}
void Clip::getActiveModControllable(ModelStackWithTimelineCounter*) {}
void Clip::expectEvent() {}
TimelineCounter* Clip::getTimelineCounterToRecordTo() {
	return nullptr;
}
Error Clip::clone(ModelStackWithTimelineCounter*, bool) const {
	return Error::NONE;
}
void Clip::setPos(ModelStackWithTimelineCounter*, int32_t, bool) {}
void Clip::setPosForParamManagers(ModelStackWithTimelineCounter*, bool) {}
void Clip::reGetParameterAutomation(ModelStackWithTimelineCounter*) {}
void Clip::processCurrentPos(ModelStackWithTimelineCounter*, uint32_t) {}
int32_t Clip::getMaxLength() {
	return 0;
}
bool Clip::deleteSoundsWhichWontSound(Song*) {
	return false;
}
Error Clip::appendClip(ModelStackWithTimelineCounter*, ModelStackWithTimelineCounter*) {
	return Error::NONE;
}
void Clip::lengthChanged(ModelStackWithTimelineCounter*, int32_t, Action*) {}
void Clip::getSuggestedParamManager(Clip*, ParamManagerForTimeline**, Sound*) {}
Error Clip::undoDetachmentFromOutput(ModelStackWithTimelineCounter*) {
	return Error::NONE;
}
bool Clip::renderAsSingleRow(ModelStackWithTimelineCounter*, TimelineView*, int32_t, uint32_t, RGB*, uint8_t*, bool,
                             int32_t, int32_t, int32_t, int32_t, bool, bool) {
	return false;
}
void Clip::clear(Action*, ModelStackWithTimelineCounter*, bool, bool) {}
void Clip::writeDataToFile(Serializer&, Song*) {}
void Clip::copyBasicsFrom(Clip const*) {}
bool Clip::wantsToBeginLinearRecording(Song*) {
	return false;
}
void Clip::incrementPos(ModelStackWithTimelineCounter*, int32_t) {}
void Clip::posReachedEnd(ModelStackWithTimelineCounter*) {}
