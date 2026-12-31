#include <M5Unified.h>
#include <M5PM1.h>
#include <Preferences.h>
#include <Wire.h>
#include <esp_sleep.h>
#include <stddef.h>

#include "CounterClockTimer.h"
#include "CounterClockFont.h"
#include "TouchCalibration.h"
#include "bitmaps.h"

#ifndef COUNTERCLOCK_VERSION
#define COUNTERCLOCK_VERSION "dev"
#endif

namespace {

	M5PM1 pm1;

	void enterL1Sleep() {
		// verify rtc power retention before shutting down any peripherals
		bool held = false;
		if (pm1.setLdoEnable(true) != M5PM1_OK ||
				pm1.ldoSetPowerHold(true) != M5PM1_OK ||
				pm1.ldoGetPowerHold(&held) != M5PM1_OK || !held) {
			Serial.println("Sleep cancelled: could not confirm L1 power hold");
			return;
		}

		const bool speakerRunning = M5.Speaker.isRunning();
		const uint8_t speakerVolume = M5.Speaker.getVolume();
		M5.Power.setVibration(0);
		M5.Speaker.end();
		M5.Display.sleep();

		// enter deep sleep immediately while the pm1 cuts main power
		if (pm1.shutdown() == M5PM1_OK) esp_deep_sleep_start();

		// recover from a failed shutdown without resetting the game
		M5.Display.wakeup();
		if (speakerRunning) {
			M5.Speaker.begin();
			M5.Speaker.setVolume(speakerVolume);
		}
		Serial.println("Sleep cancelled: PM1 shutdown failed");
	}

	// clock durations and game rules
	constexpr int MAX_PERIODS = 2;
	constexpr int UNLIMITED_TIMEOUTS = 4;
	struct GameSettings {
		int periodMinutes = 30;
		int jamSeconds = 120;
		int timeoutSeconds = 60;
		int timeoutCount = 3;
		bool jrda = false;
		int periodCount = MAX_PERIODS;
		bool operator==(const GameSettings&) const = default;
	};
	enum class Preset : uint8_t { WFTDA, JRDA, SEVENS, CUSTOM };
	constexpr const char* PRESET_LABELS[] = {"WFTDA", "JRDA", "SEVENS", "CUSTOM"};
	constexpr int PRESET_COUNT = sizeof(PRESET_LABELS) / sizeof(PRESET_LABELS[0]);
	Preset preset = Preset::WFTDA, draftPreset = Preset::WFTDA;
	GameSettings settings, customSettings, draftCustomSettings;

	GameSettings settingsForPreset(Preset choice, const GameSettings& custom) {
		switch (choice) {
			case Preset::WFTDA: return {};
			case Preset::JRDA: return {.jrda = true};
			case Preset::SEVENS: return {.periodMinutes = 21, .timeoutCount = 0, .periodCount = 1};
			case Preset::CUSTOM: return custom;
		}
		return {};
	}

	bool settingsOpen = false;
	enum class SettingsPage { PRESETS, CLOCKS, RULES, TOUCH, COUNT };
	SettingsPage settingsPage = SettingsPage::PRESETS;
	enum class TouchSetup { MENU, CAPTURE, PREVIEW, RESET };
	TouchSetup touchSetup = TouchSetup::MENU;
	constexpr TouchPosition TOUCH_TARGETS[4] = {{137, 147}, {329, 147}, {329, 317}, {137, 317}};
	TouchPosition touchSamples[4]{};
	int touchTarget = 0;
	bool samplingTouch = false;
	TouchPosition previewDot{-1, -1};
	TouchCalibration touchDraft;
	const char* touchNotice = "";
	uint32_t activeTimeoutMs = settings.timeoutSeconds * 1000UL;
	constexpr uint32_t LINEUP_MS = 30UL * 1000UL; // 0:30
	constexpr uint32_t OVERTIME_LINEUP_MS = 60UL * 1000UL; // 1:00
	constexpr uint32_t TIMEOUT_LIMIT_MS = 60UL * 60UL * 1000UL; // 1:00:00
	constexpr uint32_t HALFTIME_MS = 30UL * 60UL * 1000UL; // 30:00

	// shared display colors
	constexpr uint16_t COLOR_PINK = 0xE80E;
	constexpr uint16_t COLOR_PURPLE = 0x995A;
	constexpr uint16_t COLOR_MARINE = 0x0BF9;
	constexpr uint16_t COLOR_MINT = 0x062E;
	constexpr uint16_t COLOR_ORANGE = 0xFE20;
	constexpr uint16_t COLOR_DARK = 0x39C7;
	constexpr uint16_t COLOR_GRAY = 0x8410;

	// touch target positions, sizes, and hold durations
	constexpr int VOLUME_X = 94;
	constexpr int BUZZ_X = 372;
	constexpr int TOP_BUTTON_Y = 106;
	constexpr int BRIGHTNESS_X = VOLUME_X;
	constexpr int BRIGHTNESS_Y = 362;
	constexpr int BRIGHTNESS_TOP = 334;
	constexpr int VERSION_Y = 170;
	constexpr int SETTING_HALF_SIZE = 64;
	constexpr uint32_t HOLD_MS = 500;
	constexpr uint32_t SUDDEN_SCORING_HOLD_MS = 2000;
	constexpr uint32_t SUDDEN_SCORING_JAM_MS = 60000;
	constexpr uint32_t SLEEP_HOLD_PROMPT_MS = 1000;
	constexpr uint32_t SLEEP_HOLD_TRIGGER_MS = 3000;
	constexpr uint32_t RESET_HOLD_MS = 3000;
	constexpr uint32_t LINEUP_SAFETY_MS = 1000;
	constexpr int TEAM_LEFT_X = 56;
	constexpr int TEAM_RIGHT_X = 410;
	constexpr int FIVE_SECOND_BUTTON_X = 210;
	constexpr int FIVE_SECOND_BUTTON_Y = 325;
	constexpr int FIVE_SECOND_BUTTON_WIDTH = 60;
	constexpr int FIVE_SECOND_BUTTON_HEIGHT = 60;
	constexpr int OVERTIME_JAM_BUTTON_X = 190;
	constexpr int OVERTIME_JAM_BUTTON_Y = 325;
	constexpr int OVERTIME_JAM_BUTTON_WIDTH = 100;
	constexpr int OVERTIME_JAM_BUTTON_HEIGHT = 60;
	constexpr int TAP_MOVE_THRESHOLD = 30;
	constexpr int SWIPE_MOVE_THRESHOLD = 70;
	constexpr uint32_t OVERLAY_REPEAT_START_MS = 450;
	constexpr uint32_t OVERLAY_REPEAT_INTERVAL_MS = 140;

	// top level states of a game
	enum class GameState {
		WAIT,
		LINEUP,
		JAM,
		TIMEOUT,
		HALFTIME,
		END,
	};

	// types of timeout that share the timeout view
	enum class TimeoutMode {
		OFFICIAL,
		TEAM,
		REVIEW,
		INJURY,
	};

	// editable values shown over the running timeout view
	enum class AdjustmentOverlay {
		NONE,
		PERIOD_CLOCK,
		GAME_NUMBERS,
		RTC_TIME,
	};

	// distinct tone and vibration patterns
	enum class FeedbackSignal {
		NONE,
		ROLLING_WHISTLE,
		JAM_START,
		TIME_WARNING,
		TIMEOUT,
		JAM_END,
	};

	// hardware and touch events collected during one loop
	struct Input {
		bool primary = false;
		bool timeout = false;
		bool next = false;
		bool previous = false;
		bool swipeUp = false;
		bool swipeDown = false;
		bool cycleVolume = false;
		bool cycleBrightness = false;
		bool openSettings = false;
		bool toggleSuddenScoring = false;
		int changePage = 0;
		bool toggleBuzz = false;
		int teamTimeout = -1;
		int teamReview = -1;
		AdjustmentOverlay openOverlay = AdjustmentOverlay::NONE;
		bool overlayTap = false;
		int overlayX = 0;
		int overlayY = 0;
		bool fiveSecondLineup = false;
		bool startOvertimeJam = false;
		bool sleep = false;
		bool reset = false;
	};

	// independent clocks used by each game state
	CounterClockTimer periodClock(settings.periodMinutes * 60000UL);
	CounterClockTimer jamClock(settings.jamSeconds * 1000UL);
	CounterClockTimer lineupClock(LINEUP_MS);
	CounterClockTimer timeoutClock(TIMEOUT_LIMIT_MS);
	CounterClockTimer halftimeClock(HALFTIME_MS);

	// off-screen canvas pushed to display each frame
	M5Canvas canvas(&M5.Display);

	// current game state, clocks, and overlay state
	GameState state = GameState::WAIT;
	TimeoutMode timeoutMode = TimeoutMode::OFFICIAL;
	AdjustmentOverlay adjustmentOverlay = AdjustmentOverlay::NONE;
	int stagedRtcHour = 0;
	int stagedRtcMinute = 0;
	int period = 0;
	int jam = 0;
	uint32_t remainingAtJamEnd = 0;
	bool overtime = false;
	// game-only JRDA state. A timeout can be reclassified until it ends
	bool suddenScoring = false;
	uint32_t interruptedJamMs = 0;
	bool resumeJam = false;
	bool rollbackEarlyJam = false;

	// team timeout and review availability, including pending ones
	int spentTimeouts[2] = {0, 0};
	bool reviewAvailable[2] = {true, true};
	bool reviewRetained[2] = {false, false};
	int reviewTeam = -1;
	bool pendingSelection = false;
	bool pendingReviewRetained = false;

	enum class Volume : uint8_t { MUTED = 0, NORMAL = 127, LOUD = 250 };
	Volume volume = Volume::NORMAL;
	enum class Brightness : uint8_t { DIM = 64, MEDIUM = 127, FULL = 255 };
	Brightness brightness = Brightness::FULL;
	bool buzzEnabled = true;

	// store one versioned NVS record so a confirmed edit is committed as a unit
	// only configuration belongs here, never the draft or current game state
	constexpr char SETTINGS_KEY[] = "config_v3";
	constexpr char SETTINGS_V2_KEY[] = "config_v2";
	constexpr char SETTINGS_V1_KEY[] = "config_v1";
	struct SavedSettings {
		uint8_t periodMinutes, jamSeconds, timeoutSeconds, timeoutCount, jrda;
		Volume volume;
		Brightness brightness;
		uint8_t buzz;
		uint8_t periodCount = MAX_PERIODS;
		Preset preset = Preset::WFTDA;

		bool valid() const {
			return periodMinutes >= 5 && periodMinutes <= 60 &&
				jamSeconds >= 15 && jamSeconds <= 180 && jamSeconds % 5 == 0 &&
				timeoutSeconds >= 15 && timeoutSeconds <= 180 && timeoutSeconds % 5 == 0 &&
				timeoutCount <= UNLIMITED_TIMEOUTS && jrda <= 1 && buzz <= 1 &&
				periodCount >= 1 && periodCount <= MAX_PERIODS && preset <= Preset::CUSTOM &&
				(volume == Volume::MUTED || volume == Volume::NORMAL || volume == Volume::LOUD) &&
				(brightness == Brightness::DIM || brightness == Brightness::MEDIUM || brightness == Brightness::FULL);
		}
	};
	// Older records use the same prefix; absent fields keep their defaults.
	constexpr size_t SETTINGS_V1_SIZE = offsetof(SavedSettings, periodCount);
	constexpr size_t SETTINGS_V2_SIZE = offsetof(SavedSettings, preset);
	static_assert(SETTINGS_V1_SIZE == 8 && SETTINGS_V2_SIZE == 9 && sizeof(SavedSettings) == 10,
		"Unexpected settings layout");
	Preferences preferences;
	SavedSettings lastSaved{};
	bool preferencesReady = false;
	constexpr char TOUCH_KEY[] = "touch_v1";

	void loadTouchCalibration() {
		TouchCalibration saved;
		if (M5.Display.touch() && preferencesReady &&
				preferences.getBytesLength(TOUCH_KEY) == sizeof(saved) &&
				preferences.getBytes(TOUCH_KEY, &saved, sizeof(saved)) == sizeof(saved) &&
				saved.valid()) {
			M5.Display.panel()->setCalibrateAffine(saved.affine);
		}
	}

	bool saveTouchCalibration(bool factory) {
		if (!M5.Display.touch() || !preferencesReady) return false;
		if (factory) {
			if (preferences.isKey(TOUCH_KEY) && !preferences.remove(TOUCH_KEY)) return false;
			M5.Display.panel()->touchCalibrate();
		} else {
			if (preferences.putBytes(TOUCH_KEY, &touchDraft, sizeof(touchDraft)) != sizeof(touchDraft)) return false;
			M5.Display.panel()->setCalibrateAffine(touchDraft.affine);
		}
		return true;
	}

	void loadSettings() {
		preferencesReady = preferences.begin("counterclock");
		if (!preferencesReady) {
			Serial.println("Settings storage unavailable; using defaults");
			return;
		}
		const char* key = SETTINGS_KEY;
		size_t size = sizeof(SavedSettings);
		if (!preferences.isKey(key)) {
			key = SETTINGS_V2_KEY;
			size = SETTINGS_V2_SIZE;
			if (!preferences.isKey(key)) {
				key = SETTINGS_V1_KEY;
				size = SETTINGS_V1_SIZE;
			}
		}
		if (!preferences.isKey(key)) return;
		SavedSettings saved{};
		if (preferences.getBytes(key, &saved, size) != size || !saved.valid()) {
			Serial.println("Invalid saved settings; using defaults");
			return;
		}
		customSettings = {saved.periodMinutes, saved.jamSeconds, saved.timeoutSeconds, saved.timeoutCount,
			saved.jrda != 0, saved.periodCount};
		if (size != sizeof(saved) && customSettings != GameSettings{}) {
			saved.preset = customSettings == settingsForPreset(Preset::JRDA, customSettings) ? Preset::JRDA : Preset::CUSTOM;
		}
		lastSaved = saved;
		preset = saved.preset;
		settings = settingsForPreset(preset, customSettings);
		volume = saved.volume;
		brightness = saved.brightness;
		buzzEnabled = saved.buzz != 0;
	}

	void saveSettings() {
		const SavedSettings saved{
			static_cast<uint8_t>(customSettings.periodMinutes), static_cast<uint8_t>(customSettings.jamSeconds),
			static_cast<uint8_t>(customSettings.timeoutSeconds), static_cast<uint8_t>(customSettings.timeoutCount),
			customSettings.jrda, volume, brightness, buzzEnabled, static_cast<uint8_t>(customSettings.periodCount), preset
		};
		if (memcmp(&saved, &lastSaved, sizeof(saved)) == 0) return;
		if (!preferencesReady || preferences.putBytes(SETTINGS_KEY, &saved, sizeof(saved)) != sizeof(saved)) {
			Serial.println("Could not save settings; changes are temporary");
			return;
		}
		lastSaved = saved;
	}

	// active and queued feedback patterns plus screen-flash state
	FeedbackSignal feedbackSignal = FeedbackSignal::NONE;
	FeedbackSignal queuedFeedbackSignal = FeedbackSignal::NONE;
	FeedbackSignal queuedFeedbackSignal2 = FeedbackSignal::NONE;
	uint8_t feedbackStep = 0;
	uint32_t feedbackNextAt = 0;
	uint16_t screenFlashColor = BLACK;
	uint32_t screenFlashUntil = 0;

	// touch gesture tracking and one-shot warning state
	enum class HoldTarget {
		NONE, VOLUME, VIBRATION, BRIGHTNESS, SETTINGS, LEFT_TIMEOUT, RIGHT_TIMEOUT,
		LEFT_REVIEW, RIGHT_REVIEW, PERIOD_CLOCK, GAME_NUMBERS, RTC_TIME, SUDDEN_SCORING
	};
	HoldTarget pressedTarget = HoldTarget::NONE;
	uint32_t holdStartedAt = 0;
	bool touchStarted = false;
	bool touchHoldHandled = false;
	int touchStartX = 0;
	int touchStartY = 0;
	uint32_t touchStartAt = 0;
	uint32_t overlayRepeatNextAt = 0;
	uint32_t lineupStartedAt = 0;
	bool periodZeroWarningSent = false;
	bool leftButtonStarted = false;
	bool leftButtonSleepHandled = false;
	uint32_t leftButtonStartAt = 0;
	enum class ResetHold { IDLE, COUNTING, WAIT_FOR_RELEASE };
	ResetHold resetHold = ResetHold::IDLE;
	uint32_t resetStartedAt = 0;

	// display refresh throttle
	uint32_t lastDrawAt = 0;

	// poll the status indicators independently of the display frame rate
	constexpr uint32_t STATUS_INTERVAL_MS = 1000;
	constexpr uint32_t BATTERY_INTERVAL_MS = 15000;
	int batteryLevel = 0;
	bool charging = false;
	char rtcText[8] = "--:--";
	bool refreshStatus = true;

	void updateDisplayStatus() {
		if (settingsOpen || adjustmentOverlay != AdjustmentOverlay::NONE) return;
		static uint32_t lastStatusAt = 0;
		static uint32_t lastBatteryAt = 0;
		static bool batteryValid = false;
		const uint32_t now = millis();
		if (!refreshStatus && now - lastStatusAt < STATUS_INTERVAL_MS) return;
		refreshStatus = false;
		lastStatusAt = now;

		charging = M5.Power.isCharging() == m5::Power_Class::is_charging;
		if (!batteryValid || now - lastBatteryAt >= BATTERY_INTERVAL_MS) {
			const int level = M5.Power.getBatteryLevel();
			// keep the last reading on I2C failure and retry on the next poll
			if (level >= 0) {
				batteryLevel = min(level, 100);
				lastBatteryAt = now;
				batteryValid = true;
			}
		}

		if (M5.Rtc.isEnabled()) {
			const auto time = M5.Rtc.getTime();
			if (time.hours >= 0 && time.minutes >= 0) {
				snprintf(rtcText, sizeof(rtcText), "%02d:%02d", time.hours, time.minutes);
				return;
			}
		}
		strcpy(rtcText, "--:--");
	}

	// return the status label for the active state and timeout type
	const char* statusLabel() {
		switch (state) {
			case GameState::WAIT: return "PUSH RIGHT BUTTON"; // "PRESS BUTTON TO START"
			case GameState::LINEUP: return overtime ? "OVERTIME LINEUP" : "LINEUP";
			case GameState::JAM: return overtime ? "OVERTIME JAM" : "JAM";
			case GameState::TIMEOUT:
				switch (timeoutMode) {
					case TimeoutMode::OFFICIAL: return "OFFICIAL TIMEOUT";
					case TimeoutMode::TEAM: return "TEAM TIMEOUT";
					case TimeoutMode::REVIEW: return "OFFICIAL REVIEW";
					case TimeoutMode::INJURY: return "INJURY TIMEOUT";
				}
			case GameState::HALFTIME: return "HALFTIME";
			case GameState::END: return "END OF GAME";
		}
		return "FORGOT LABEL"; // sorry
	};

	// return the accent color for the active game state
	uint16_t statusColor() {
		switch (state) {
			case GameState::LINEUP: return COLOR_ORANGE;
			case GameState::JAM: return COLOR_MINT;
			case GameState::TIMEOUT: return COLOR_PURPLE;
			case GameState::HALFTIME: return COLOR_MARINE;
			case GameState::WAIT:
			case GameState::END: return COLOR_PINK;
		}
		return WHITE;
	};

	// start a feedback pattern from its first step
	void startFeedback(FeedbackSignal signal) {
		feedbackSignal = signal;
		feedbackStep = 0;
		feedbackNextAt = 0;
	}

	// queue feedback: important signals play in order
	void queueFeedback(FeedbackSignal signal) {
		if (feedbackSignal == FeedbackSignal::NONE) {
			startFeedback(signal);
		} else if (queuedFeedbackSignal == FeedbackSignal::NONE) {
			queuedFeedbackSignal = signal;
		} else {
			queuedFeedbackSignal2 = signal;
		}
	};

	// feedback pattern shortcuts
	void rollingWhistle() { startFeedback(FeedbackSignal::ROLLING_WHISTLE); }
	void jamStartSignal() { startFeedback(FeedbackSignal::JAM_START); }
	void timeWarningSignal() { startFeedback(FeedbackSignal::TIME_WARNING); }
	void timeoutSignal() { startFeedback(FeedbackSignal::TIMEOUT); }
	void jamEndSignal() { startFeedback(FeedbackSignal::JAM_END); }

	// advance the current tone and vibration pattern without blocking the clocks
	void updateFeedback() {
		if (feedbackSignal == FeedbackSignal::NONE || millis() < feedbackNextAt) return;

		// pattern arrays define vibration level, step duration, and tone frequency
		static const uint8_t jamStart[]      = { 220, 0 };
		static const uint16_t jamStartTime[] = { 120, 1 };
		static const uint16_t jamStartTone[] = { 2200, 0 };
		static const uint8_t warning[]       = { 210, 0 };
		static const uint16_t warningTime[]  = { 160, 1 };
		static const uint16_t warningTone[]  = { 1100, 0 };
		static const uint8_t timeoutPulse[]  = { 240, 0, 240, 0, 240, 0, 240, 0 };
		static const uint16_t timeoutTime[]  = { 300, 100, 300, 100, 300, 100, 300, 1 };
		static const uint16_t timeoutTone[]  = { 1800, 0, 1800, 0, 1800, 0, 1800, 0 };
		static const uint8_t jamEnd[]        = { 220, 0, 220, 0, 220, 0, 220, 0 };
		static const uint16_t jamEndTime[]   = { 80, 50, 80, 50, 80, 50, 80, 1 };
		static const uint16_t jamEndTone[]   = { 2200, 0, 2200, 0, 2200, 0, 2200, 0 };
		static const uint8_t rolling[]       = { 110, 145, 180, 220, 180, 145, 110, 0 };
		static const uint16_t rollingTime[]  = { 45, 45, 45, 80, 45, 45, 90, 1 };
		static const uint16_t rollingTone[]  = { 2000, 1850, 1700, 1500, 1700, 1850, 2000, 0 };

		// select the arrays belonging to the active signal
		const uint8_t* levels = warning;
		const uint16_t* times = warningTime;
		const uint16_t* tones = warningTone;
		uint8_t length = sizeof(warning);
		switch (feedbackSignal) {
			case FeedbackSignal::ROLLING_WHISTLE:
				levels = rolling;
				times = rollingTime;
				tones = rollingTone;
				length = sizeof(rolling);
				break;
			case FeedbackSignal::JAM_START:
				levels = jamStart;
				times = jamStartTime;
				tones = jamStartTone;
				length = sizeof(jamStart);
				break;
			case FeedbackSignal::TIMEOUT:
				levels = timeoutPulse;
				times = timeoutTime;
				tones = timeoutTone;
				length = sizeof(timeoutPulse);
				break;
			case FeedbackSignal::JAM_END:
				levels = jamEnd;
				times = jamEndTime;
				tones = jamEndTone;
				length = sizeof(jamEnd);
				break;
			case FeedbackSignal::TIME_WARNING:
			case FeedbackSignal::NONE:
				break;
		}

		// play this step, then start the next queued signal when complete
		M5.Power.setVibration(buzzEnabled ? levels[feedbackStep] : 0);
		if (volume != Volume::MUTED && tones[feedbackStep]) {
			M5.Speaker.tone(tones[feedbackStep], times[feedbackStep], 0, true);
		} else {
			M5.Speaker.stop(0);
		}
		feedbackNextAt = millis() + times[feedbackStep];
		if (++feedbackStep >= length) {
			feedbackSignal = FeedbackSignal::NONE;
			M5.Power.setVibration(0);
			M5.Speaker.stop(0);
			if (queuedFeedbackSignal != FeedbackSignal::NONE) {
				const FeedbackSignal next = queuedFeedbackSignal;
				queuedFeedbackSignal = queuedFeedbackSignal2;
				queuedFeedbackSignal2 = FeedbackSignal::NONE;
				startFeedback(next);
			}
		}
	};

	bool canSelectReview(int team) {
		return preset != Preset::SEVENS && (reviewAvailable[team] ||
			(pendingSelection && timeoutMode == TimeoutMode::REVIEW && reviewTeam == team));
	}

	bool settingsAvailable() {
		return state == GameState::WAIT || state == GameState::TIMEOUT || state == GameState::HALFTIME;
	}

	bool canSelectInjury() {
		return settings.jrda && !overtime && !resumeJam && interruptedJamMs > 0;
	}

	bool canToggleSuddenScoring() {
		return state == GameState::HALFTIME && settings.jrda;
	}

	uint32_t holdDurationMs() {
		return pressedTarget == HoldTarget::SUDDEN_SCORING ? SUDDEN_SCORING_HOLD_MS : HOLD_MS;
	}

	int remainingTimeouts(int team) {
		if (settings.timeoutCount == UNLIMITED_TIMEOUTS) return UNLIMITED_TIMEOUTS;
		return max(0, settings.timeoutCount - spentTimeouts[team]);
	}

	HoldTarget holdTargetAt(int x, int y) {
		if (settingsOpen || adjustmentOverlay != AdjustmentOverlay::NONE) return HoldTarget::NONE;
		const bool inTimeout = state == GameState::TIMEOUT;
		HoldTarget hit = HoldTarget::NONE;
		// prefer the current target within a 10px margin at shared edges
		auto check = [&](HoldTarget target, int left, int top, int right, int bottom) {
			const int margin = target == pressedTarget ? 10 : 0;
			if (x >= left - margin && x <= right + margin &&
					y >= top - margin && y <= bottom + margin &&
					(hit == HoldTarget::NONE || target == pressedTarget)) hit = target;
		};
		if (inTimeout) {
			check(HoldTarget::GAME_NUMBERS, 125, 30, 341, 96);
			check(HoldTarget::PERIOD_CLOCK, 125, 97, 341, 165);
			check(HoldTarget::RTC_TIME, 110, 394, 356, 465);
			if (remainingTimeouts(0)) check(HoldTarget::LEFT_TIMEOUT, 0, 134, 116, 282);
			if (remainingTimeouts(1)) check(HoldTarget::RIGHT_TIMEOUT, 350, 134, 466, 282);
			if (canSelectReview(0)) check(HoldTarget::LEFT_REVIEW, 0, 283, 116, BRIGHTNESS_TOP - 1);
			if (canSelectReview(1)) check(HoldTarget::RIGHT_REVIEW, 350, 283, 466, BRIGHTNESS_TOP - 1);
		}
		constexpr int r = SETTING_HALF_SIZE;
		const int bottom = inTimeout ? 133 : TOP_BUTTON_Y + r;
		check(HoldTarget::VOLUME, VOLUME_X - r, TOP_BUTTON_Y - r, inTimeout ? 124 : VOLUME_X + r, bottom);
		check(HoldTarget::VIBRATION, inTimeout ? 342 : BUZZ_X - r, TOP_BUTTON_Y - r, BUZZ_X + r, bottom);
		check(HoldTarget::BRIGHTNESS, BRIGHTNESS_X - r, inTimeout ? BRIGHTNESS_TOP : BRIGHTNESS_Y - r, BRIGHTNESS_X + r, inTimeout ? 393 : BRIGHTNESS_Y + r);
		if (settingsAvailable()) {
			check(HoldTarget::SETTINGS, BUZZ_X - r, inTimeout ? BRIGHTNESS_TOP : BRIGHTNESS_Y - r, BUZZ_X + r, inTimeout ? 393 : BRIGHTNESS_Y + r);
		}
		if (canToggleSuddenScoring()) check(HoldTarget::SUDDEN_SCORING, 159, 318, 307, 395);
		return hit;
	}

	// shared layout for drawing, taps and press-and-hold repeats
	constexpr int MENU_CENTER = 233;
	constexpr int MENU_MINUS_X = 86;
	constexpr int MENU_PLUS_X = 380;
	constexpr int MENU_NAV_OFFSET = 99;
	constexpr int MENU_TITLE_Y = 86;
	constexpr int MENU_ACTION_OFFSET = 66;
	constexpr int MENU_ACTION_Y = 378;
	constexpr int PRESET_BUTTON_WIDTH = 240;

	int menuRowY(int row) {
		if (settingsOpen && settingsPage == SettingsPage::PRESETS) return 144 + 60 * row;
		return settingsOpen ? 150 + 80 * row : 175 + 110 * row;
	}

	int menuRowAt(int y) {
		const bool presetsPage = settingsOpen && settingsPage == SettingsPage::PRESETS;
		const int count = presetsPage ? PRESET_COUNT : (settingsOpen ? 3 : 2);
		const int halfHeight = presetsPage ? 25 : (settingsOpen ? 40 : 48);
		for (int row = 0; row < count; ++row) {
			const int offset = y - menuRowY(row);
			if (offset >= -halfHeight && offset < halfHeight) return row;
		}
		return -1;
	}

	int menuDirection(int x) {
		if (abs(x - MENU_MINUS_X) <= 44) return -1;
		if (abs(x - MENU_PLUS_X) <= 44) return 1;
		return 0;
	}

	enum class MenuAction { NONE, CANCEL, DONE };
	MenuAction menuActionAt(int x, int y, bool canCancel) {
		if (abs(y - MENU_ACTION_Y) > 28) return MenuAction::NONE;
		if (canCancel && abs(x - (MENU_CENTER - MENU_ACTION_OFFSET)) <= 63) return MenuAction::CANCEL;
		const int doneX = MENU_CENTER + (canCancel ? MENU_ACTION_OFFSET : 0);
		return abs(x - doneX) <= 63 ? MenuAction::DONE : MenuAction::NONE;
	}

	// convert physical buttons and touch gestures into one frame of input
	Input readInput() {
		Input input;

		// both buttons take priority over sleep, game actions and touch gestures
		const bool yellow = M5.BtnA.isPressed();
		const bool blue = M5.BtnB.isPressed();
		if (resetHold == ResetHold::IDLE && yellow && blue) {
			resetHold = ResetHold::COUNTING;
			resetStartedAt = millis();
			leftButtonStarted = false;
			touchStarted = false;
			pressedTarget = HoldTarget::NONE;
		}
		if (resetHold != ResetHold::IDLE) {
			if (resetHold == ResetHold::COUNTING) {
				if (!yellow || !blue) {
					resetHold = ResetHold::WAIT_FOR_RELEASE;
				} else if (millis() - resetStartedAt >= RESET_HOLD_MS) {
					input.reset = true;
					resetHold = ResetHold::WAIT_FOR_RELEASE;
				}
			}
			// consume both releases even if the countdown was cancelled
			if (!yellow && !blue) resetHold = ResetHold::IDLE;
			return input;
		}

		// yellow button: short press timeout, long press sleep
		if (M5.BtnA.wasPressed()) {
			leftButtonStarted = true;
			leftButtonSleepHandled = false;
			leftButtonStartAt = millis();
		}
		if (leftButtonStarted && M5.BtnA.isPressed() && !leftButtonSleepHandled &&
				millis() - leftButtonStartAt >= SLEEP_HOLD_TRIGGER_MS) {
			input.sleep = true;
			leftButtonSleepHandled = true;
		}
		if (leftButtonStarted && M5.BtnA.wasReleased()) {
			const uint32_t heldFor = millis() - leftButtonStartAt;
			if (!leftButtonSleepHandled && heldFor < SLEEP_HOLD_PROMPT_MS) {
				input.timeout = true;
			}
			leftButtonStarted = false;
		}
		input.next = input.timeout;

		// blue button: next logical game action
		input.primary = M5.BtnB.wasPressed();
		input.previous = M5.BtnB.wasHold() && M5.BtnB.wasReleased();

		if (settingsOpen && touchSetup != TouchSetup::MENU) return input;

		// record the origin and start time of a new touch
		auto touch = M5.Touch.getDetail();
		if (touch.wasPressed()) {
			touchStarted = true;
			touchHoldHandled = false;
			touchStartX = touch.x;
			touchStartY = touch.y;
			touchStartAt = millis();
			pressedTarget = HoldTarget::NONE;
			overlayRepeatNextAt = 0;
		}
		if (touchStarted && touch.isPressed() && !touchHoldHandled) {
			const bool swiping = state != GameState::TIMEOUT &&
				(abs(touch.x - touchStartX) > SWIPE_MOVE_THRESHOLD || abs(touch.y - touchStartY) > SWIPE_MOVE_THRESHOLD);
			const auto target = swiping ? HoldTarget::NONE : holdTargetAt(touch.x, touch.y);
			if (target != pressedTarget) {
				pressedTarget = target;
				holdStartedAt = millis();
			}
			if (target != HoldTarget::NONE && millis() - holdStartedAt >= holdDurationMs()) {
				switch (target) {
					case HoldTarget::VOLUME: input.cycleVolume = true; break;
					case HoldTarget::VIBRATION: input.toggleBuzz = true; break;
					case HoldTarget::BRIGHTNESS: input.cycleBrightness = true; break;
					case HoldTarget::SETTINGS: input.openSettings = true; break;
					case HoldTarget::SUDDEN_SCORING: input.toggleSuddenScoring = true; break;
					case HoldTarget::LEFT_TIMEOUT: input.teamTimeout = 0; break;
					case HoldTarget::RIGHT_TIMEOUT: input.teamTimeout = 1; break;
					case HoldTarget::LEFT_REVIEW: input.teamReview = 0; break;
					case HoldTarget::RIGHT_REVIEW: input.teamReview = 1; break;
					case HoldTarget::PERIOD_CLOCK: input.openOverlay = AdjustmentOverlay::PERIOD_CLOCK; break;
					case HoldTarget::GAME_NUMBERS: input.openOverlay = AdjustmentOverlay::GAME_NUMBERS; break;
					case HoldTarget::RTC_TIME: input.openOverlay = AdjustmentOverlay::RTC_TIME; break;
					case HoldTarget::NONE: break;
				}
				touchHoldHandled = true;
			}
		}

		if (touchStarted && pressedTarget == HoldTarget::NONE &&
				(settingsOpen || adjustmentOverlay != AdjustmentOverlay::NONE) && touch.isPressed() &&
				abs(touch.x - touchStartX) < TAP_MOVE_THRESHOLD &&
				abs(touch.y - touchStartY) < TAP_MOVE_THRESHOLD) {
			const uint32_t heldFor = millis() - touchStartAt;
			const int row = menuRowAt(touchStartY);
			const bool onOverlayAdjustButton = row >= 0 && menuDirection(touchStartX) != 0 &&
				(!settingsOpen || settingsPage == SettingsPage::CLOCKS ||
					(settingsPage == SettingsPage::RULES && row <= 1));
			if (onOverlayAdjustButton && heldFor >= OVERLAY_REPEAT_START_MS &&
					(overlayRepeatNextAt == 0 || millis() >= overlayRepeatNextAt)) {
				input.overlayTap = true;
				input.overlayX = touchStartX;
				input.overlayY = touchStartY;
				touchHoldHandled = true;
				overlayRepeatNextAt = millis() + OVERLAY_REPEAT_INTERVAL_MS;
			}
		}

		// interpret taps and swipes by distance when the touch is released
		if (touchStarted && touch.wasReleased()) {
			touchStarted = false;
			pressedTarget = HoldTarget::NONE;
			const int dx = touch.x - touchStartX;
			const int dy = touch.y - touchStartY;
			const bool isTap = abs(dx) < TAP_MOVE_THRESHOLD && abs(dy) < TAP_MOVE_THRESHOLD;
			const bool isSwipe = abs(dx) > SWIPE_MOVE_THRESHOLD || abs(dy) > SWIPE_MOVE_THRESHOLD;

			// send taps to an open adjustment overlay
			if (settingsOpen && !touchHoldHandled && isSwipe && abs(dx) > abs(dy)) {
				input.changePage = dx < 0 ? 1 : -1;
			} else if (!touchHoldHandled && (settingsOpen || adjustmentOverlay != AdjustmentOverlay::NONE) &&
					isTap) {
				input.overlayTap = true;
				input.overlayX = touch.x;
				input.overlayY = touch.y;
			// activate the contextual five-second or overtime button
			} else if (!touchHoldHandled && adjustmentOverlay == AdjustmentOverlay::NONE &&
								(state == GameState::LINEUP || state == GameState::END) && isTap &&
								touchStartX >= FIVE_SECOND_BUTTON_X - 15 &&
								touchStartX <= FIVE_SECOND_BUTTON_X + FIVE_SECOND_BUTTON_WIDTH + 15 &&
								touchStartY >= FIVE_SECOND_BUTTON_Y - 15 &&
								touchStartY <= FIVE_SECOND_BUTTON_Y + FIVE_SECOND_BUTTON_HEIGHT + 50) {
				if (state == GameState::LINEUP) {
					input.fiveSecondLineup = true;
				} else {
					input.startOvertimeJam = true;
				}
			// preserve the lineup swipe shortcut for setting five seconds
			} else if (!touchHoldHandled && adjustmentOverlay == AdjustmentOverlay::NONE &&
								isSwipe) {
				if (abs(dy) > abs(dx)) {
					input.swipeUp = dy < 0;
					input.swipeDown = dy > 0;
				}
			}
		}

		return input;
	}

	void beginOfficialTimeout();

	// cancel the uncommitted timeout or review selection
	void clearPendingTimeoutSelection() {
		pendingSelection = false;
		pendingReviewRetained = false;
		reviewTeam = -1;
	};

	bool applySpeakerVolume() {
		if (volume == Volume::MUTED) {
			M5.Speaker.end();
			return false;
		}
		M5.Speaker.setVolume(static_cast<uint8_t>(volume));
		if (M5.Speaker.begin()) return true;
		M5.Speaker.end();
		Serial.println("Could not start speaker");
		return false;
	}

	// apply tone and vibration toggles, with feedback flash
	void updateFeedbackSettings(const Input& input) {
		if (adjustmentOverlay != AdjustmentOverlay::NONE) return;
		if (input.cycleBrightness) {
			switch (brightness) {
				case Brightness::FULL:   brightness = Brightness::DIM; break;
				case Brightness::DIM:    brightness = Brightness::MEDIUM; break;
				case Brightness::MEDIUM: brightness = Brightness::FULL; break;
			}
			M5.Display.setBrightness(static_cast<uint8_t>(brightness));
		}
		if (input.cycleVolume) {
			switch (volume) {
				case Volume::MUTED:  volume = Volume::NORMAL; break;
				case Volume::NORMAL: volume = Volume::LOUD; break;
				case Volume::LOUD:   volume = Volume::MUTED; break;
			}
			const bool speakerReady = applySpeakerVolume();
			screenFlashColor = volume == Volume::MUTED ? RED : GREEN;
			screenFlashUntil = millis() + 350;
			if (speakerReady) M5.Speaker.tone(1000, 120);
		}
		if (input.toggleBuzz) {
			buzzEnabled = !buzzEnabled;
			screenFlashColor = buzzEnabled ? GREEN : RED;
			screenFlashUntil = millis() + 350;
			if (buzzEnabled) {
				M5.Power.setVibration(200);
				delay(120);
			}
			M5.Power.setVibration(0);
		}
		if (input.cycleBrightness || input.cycleVolume || input.toggleBuzz) saveSettings();
	};

	// make one team timeout the only pending timeout selection
	void beginTeamTimeout(int team) {
		if (state != GameState::TIMEOUT) return;
		if (!remainingTimeouts(team)) {
			screenFlashColor = RED;
			screenFlashUntil = millis() + 350;
			return;
		}

		clearPendingTimeoutSelection();
		timeoutMode = TimeoutMode::TEAM;
		reviewTeam = team;
		pendingSelection = true;
		screenFlashColor = GREEN;
		screenFlashUntil = millis() + 350;
	};

	// select a teams review or toggle the active review between lost and retained
	void beginOrToggleReview(int team) {
		if (state != GameState::TIMEOUT) return;
		const bool sameActiveReview = pendingSelection && timeoutMode == TimeoutMode::REVIEW && reviewTeam == team;
		if (!canSelectReview(team)) {
			screenFlashColor = RED;
			screenFlashUntil = millis() + 350;
			return;
		}

		if (!sameActiveReview) {
			clearPendingTimeoutSelection();
			timeoutMode = TimeoutMode::REVIEW;
			reviewTeam = team;
			pendingSelection = true;
			screenFlashColor = RED;
		} else {
			pendingReviewRetained = !pendingReviewRetained;
			screenFlashColor = pendingReviewRetained ? GREEN : RED;
		}
		screenFlashUntil = millis() + 350;
	};

	// apply team-icon input only while in timeout state
	void updateTeamIconControls(const Input& input) {
		if (state != GameState::TIMEOUT) return;
		if (input.teamTimeout >= 0) beginTeamTimeout(input.teamTimeout);
		if (input.teamReview >= 0) beginOrToggleReview(input.teamReview);
	};

	// open an adjustment overlay and stage the current rtc time when changed
	void openAdjustmentOverlay(AdjustmentOverlay overlay) {
		adjustmentOverlay = overlay;
		if (overlay == AdjustmentOverlay::RTC_TIME && M5.Rtc.isEnabled()) {
			const auto time = M5.Rtc.getTime();
			stagedRtcHour = time.hours;
			stagedRtcMinute = time.minutes;
		}
	};

	// refresh the displayed time immediately after saving
	void commitRtcTime() {
		if (M5.Rtc.isEnabled()) {
			M5.Rtc.setTime({static_cast<int8_t>(stagedRtcHour), static_cast<int8_t>(stagedRtcMinute), 0});
			refreshStatus = true;
		}
	};

	// handle taps in an adjustment overlay while clocks continue running
	void updateAdjustmentOverlay(const Input& input) {
		// close overlays that are no longer inside a timeout
		if (state != GameState::TIMEOUT) {
			adjustmentOverlay = AdjustmentOverlay::NONE;
			return;
		}

		// open the requested overlay and keep normal timeout behavior otherwise
		if (input.openOverlay != AdjustmentOverlay::NONE) {
			openAdjustmentOverlay(input.openOverlay);
		}
		if (adjustmentOverlay == AdjustmentOverlay::NONE) return;

		// physical buttons dismiss the overlay without changing the rtc
		if (input.primary || input.timeout) {
			adjustmentOverlay = AdjustmentOverlay::NONE;
			return;
		}
		if (!input.overlayTap) return;

		// finish or cancel from the bottom action buttons
		const bool editingRtc = adjustmentOverlay == AdjustmentOverlay::RTC_TIME;
		const auto action = menuActionAt(input.overlayX, input.overlayY, editingRtc);
		if (action != MenuAction::NONE) {
			if (editingRtc && action == MenuAction::DONE) commitRtcTime();
			adjustmentOverlay = AdjustmentOverlay::NONE;
			return;
		}

		const int row = menuRowAt(input.overlayY);
		const int direction = menuDirection(input.overlayX);
		if (row < 0 || direction == 0) return;
		switch (adjustmentOverlay) {
			case AdjustmentOverlay::PERIOD_CLOCK:
				periodClock.adjustRemaining(direction * (row == 0 ? 60000 : 1000));
				if (!periodClock.done()) periodZeroWarningSent = false;
				break;
			case AdjustmentOverlay::GAME_NUMBERS:
				if (row == 0) {
					// lowering the configured count can leave period two in progress
					period = constrain(period + direction, 1, max(period, settings.periodCount));
				} else {
					jam = constrain(jam + direction, 0, 99);
					rollbackEarlyJam = false;
				}
				break;
			case AdjustmentOverlay::RTC_TIME:
				if (row == 0) {
					stagedRtcHour = (stagedRtcHour + direction + 24) % 24;
				} else {
					stagedRtcMinute = (stagedRtcMinute + direction + 60) % 60;
				}
				break;
			case AdjustmentOverlay::NONE:
				break;
		}
	};

	// commit the single pending timeout or review when leaving timeout mode
	void finalizeTimeoutChanges() {
		if (pendingSelection && reviewTeam >= 0) {
			if (timeoutMode == TimeoutMode::TEAM && settings.timeoutCount != UNLIMITED_TIMEOUTS) {
				++spentTimeouts[reviewTeam];
			} else if (timeoutMode == TimeoutMode::REVIEW) {
				reviewAvailable[reviewTeam] = pendingReviewRetained;
				reviewRetained[reviewTeam] = pendingReviewRetained;
			}
		}
		clearPendingTimeoutSelection();
	};

	// restore all game clocks, timeouts, and ui state
	void resetGame() {
		periodClock.setDuration(settings.periodMinutes * 60000UL);
		jamClock.setDuration(settings.jamSeconds * 1000UL);
		lineupClock.setDuration(LINEUP_MS);
		lineupClock.reset();
		timeoutClock.reset();
		halftimeClock.reset();
		period = 0;
		jam = 0;
		remainingAtJamEnd = 0;
		overtime = false;
		suddenScoring = false;
		interruptedJamMs = 0;
		resumeJam = false;
		rollbackEarlyJam = false;
		spentTimeouts[0] = spentTimeouts[1] = 0;
		settingsOpen = false;
		reviewAvailable[0] = reviewAvailable[1] = true;
		reviewRetained[0] = reviewRetained[1] = false;
		clearPendingTimeoutSelection();
		adjustmentOverlay = AdjustmentOverlay::NONE;
		periodZeroWarningSent = false;
		timeoutMode = TimeoutMode::OFFICIAL;
		state = GameState::WAIT;
	};

	// start lineup, optionally resuming the period clock
	void beginLineup(bool resumePeriod = false) {
		state = GameState::LINEUP;
		lineupStartedAt = millis();
		lineupClock.reset();
		lineupClock.start();
		if (resumePeriod) periodClock.start(); // FIXME check if this is accurate. if period clock is stopped, it should start at jam start. hat was i thinking back then?
	};

	// move to halftime or end-of-game and signal the transition
	void finishPeriod() {
		interruptedJamMs = 0;
		state = !overtime && period < settings.periodCount ? GameState::HALFTIME : GameState::END;
		halftimeClock.reset();
		if (state == GameState::HALFTIME) halftimeClock.start();
		queueFeedback(FeedbackSignal::ROLLING_WHISTLE);
	};

	// pause play and enter an official timeout before a team/type is selected
	void beginOfficialTimeout() {
		// a timeout from lineup keeps the time captured at call-off
		if (state == GameState::JAM) {
			interruptedJamMs = settings.jrda && !overtime ? jamClock.remainingMs() : 0;
			rollbackEarlyJam = jamClock.elapsedMs() < 3000 && jam > 0;
			if (rollbackEarlyJam && !canSelectInjury()) {
				--jam;
				rollbackEarlyJam = false;
			}
		}
		activeTimeoutMs = settings.timeoutSeconds * 1000UL;
		remainingAtJamEnd = periodClock.remainingMs();
		periodClock.pause();
		lineupClock.reset();
		jamClock.reset();
		timeoutClock.reset();
		timeoutClock.start();
		timeoutMode = TimeoutMode::OFFICIAL;
		clearPendingTimeoutSelection();
		state = GameState::TIMEOUT;
		timeoutSignal();
	};

	// commit timeout changes and return to lineup or finish the period
	void resumeFromTimeout() {
		settingsOpen = false;
		if (touchStarted) touchHoldHandled = true;
		pressedTarget = HoldTarget::NONE;
		finalizeTimeoutChanges();
		adjustmentOverlay = AdjustmentOverlay::NONE;
		timeoutClock.reset();
		reviewTeam = -1;
		const bool injury = timeoutMode == TimeoutMode::INJURY && canSelectInjury();
		if (injury) resumeJam = true;
		if (!resumeJam) {
			if (rollbackEarlyJam && jam > 0) --jam;
			interruptedJamMs = 0;
		}
		rollbackEarlyJam = false;
		if (periodClock.done() && !resumeJam) {
			finishPeriod();
		} else {
			const bool official = timeoutMode == TimeoutMode::OFFICIAL || injury;
			beginLineup(official && remainingAtJamEnd < LINEUP_MS);
			rollingWhistle();
		}
	};

	void updateTouchSetup(const Input& input) {
		if (input.timeout) {
			touchSetup = TouchSetup::MENU;
			touchNotice = "";
			return;
		}
		if (input.primary && (touchSetup == TouchSetup::RESET || touchSetup == TouchSetup::PREVIEW)) {
			touchNotice = saveTouchCalibration(touchSetup == TouchSetup::RESET) ? "SAVED" : "COULD NOT SAVE";
			touchSetup = TouchSetup::MENU;
			return;
		}
		if (touchSetup == TouchSetup::RESET) return;
		if (resetHold != ResetHold::IDLE) {
			samplingTouch = false;
			return;
		}

		const auto& touch = M5.Touch.getDetail();
		const auto& raw = M5.Touch.getTouchPointRaw();
		const TouchPosition position{raw.x, raw.y};
		if (touchSetup == TouchSetup::PREVIEW) {
			if (touch.isPressed()) previewDot = touchDraft.position(position);
			return;
		}
		if (touch.wasPressed()) {
			touchSamples[touchTarget] = position;
			samplingTouch = true;
		}
		if (samplingTouch && touch.isPressed()) {
			const auto sample = touchSamples[touchTarget];
			if (abs(position.x - sample.x) > 8 || abs(position.y - sample.y) > 8) samplingTouch = false;
		}
		if (!samplingTouch || !touch.wasReleased()) return;
		samplingTouch = false;
		if (++touchTarget != sizeof(TOUCH_TARGETS) / sizeof(TOUCH_TARGETS[0])) return;
		if (touchDraft.fit(touchSamples, TOUCH_TARGETS)) {
			touchSetup = TouchSetup::PREVIEW;
			previewDot = {-1, -1};
		} else {
			touchSetup = TouchSetup::MENU;
			touchNotice = "TRY AGAIN";
		}
	}

	void updateSettings(const Input& input) {
		if (touchSetup != TouchSetup::MENU) {
			updateTouchSetup(input);
			return;
		}
		if (input.primary || input.timeout) {
			settingsOpen = false;
			return;
		}
		const int x = input.overlayX, y = input.overlayY;
		int step = input.changePage;
		if (input.overlayTap && abs(y - MENU_TITLE_Y) <= 30 &&
				abs(abs(x - MENU_CENTER) - MENU_NAV_OFFSET) <= 40) {
			step = x < MENU_CENTER ? -1 : 1;
		}
		if (step) {
			constexpr int pages = static_cast<int>(SettingsPage::COUNT);
			settingsPage = static_cast<SettingsPage>((static_cast<int>(settingsPage) + step + pages) % pages);
			return;
		}
		if (!input.overlayTap) return;
		const auto action = menuActionAt(x, y, true);
		if (action != MenuAction::NONE) {
			if (action == MenuAction::DONE) {
				preset = draftPreset;
				customSettings = draftCustomSettings;
				settings = settingsForPreset(preset, customSettings);
				saveSettings();
				if (!settings.jrda) {
					suddenScoring = false;
					resumeJam = false;
					interruptedJamMs = 0;
					if (timeoutMode == TimeoutMode::INJURY) timeoutMode = TimeoutMode::OFFICIAL;
				}
				if (preset == Preset::SEVENS && timeoutMode != TimeoutMode::OFFICIAL) {
					clearPendingTimeoutSelection();
					timeoutMode = TimeoutMode::OFFICIAL;
				}
				if (state == GameState::WAIT) periodClock.setDuration(settings.periodMinutes * 60000UL);
				if (timeoutMode != TimeoutMode::TEAM) activeTimeoutMs = settings.timeoutSeconds * 1000UL;
				if (state == GameState::HALFTIME && period >= settings.periodCount) {
					halftimeClock.reset();
					state = GameState::END;
				}
			}
			settingsOpen = false;
			return;
		}
		if (settingsPage == SettingsPage::TOUCH) {
			if (M5.Display.touch() && abs(x - MENU_CENTER) <= 120) {
				if (abs(y - 170) <= 28) {
					touchTarget = 0;
					samplingTouch = false;
					touchNotice = "";
					touchSetup = TouchSetup::CAPTURE;
				} else if (abs(y - 280) <= 28) {
					touchSetup = TouchSetup::RESET;
				}
			}
			return;
		}
		const int row = menuRowAt(y);
		if (row < 0) return;
		if (settingsPage == SettingsPage::PRESETS) {
			if (abs(x - MENU_CENTER) <= PRESET_BUTTON_WIDTH / 2) draftPreset = static_cast<Preset>(row);
			return;
		}

		const int direction = menuDirection(x);
		const GameSettings shown = settingsForPreset(draftPreset, draftCustomSettings);
		const auto edit = [&](auto field, auto value) {
			if (shown.*field == value) return;
			draftCustomSettings.*field = value;
			draftPreset = Preset::CUSTOM;
		};
		if (settingsPage == SettingsPage::RULES) {
			if (row == 0) edit(&GameSettings::periodCount, constrain(shown.periodCount + direction, 1, MAX_PERIODS));
			if (row == 1) edit(&GameSettings::timeoutCount, constrain(shown.timeoutCount + direction, 0, UNLIMITED_TIMEOUTS));
			if (row == 2 && x >= 100 && x <= 366) edit(&GameSettings::jrda, !shown.jrda);
		} else {
			if (row == 0) edit(&GameSettings::periodMinutes, constrain(shown.periodMinutes + direction, 5, 60));
			if (row == 1) edit(&GameSettings::jamSeconds, constrain(shown.jamSeconds + direction * 5, 15, 180));
			if (row == 2) edit(&GameSettings::timeoutSeconds, constrain(shown.timeoutSeconds + direction * 5, 15, 180));
		}
	}

	// run this once per frame, including when a settings or clock editor is open
	void updateTimeoutClock() {
		if (state != GameState::TIMEOUT) return;
		if (timeoutMode == TimeoutMode::TEAM && timeoutClock.elapsedMs() >= activeTimeoutMs) {
			resumeFromTimeout();
		} else if (timeoutClock.ticked()) {
			const uint32_t displayedElapsed = (timeoutClock.elapsedMs() + 999) / 1000;
			if (displayedElapsed == activeTimeoutMs / 1000 - 10) timeWarningSignal();
		}
	}

	// advance the game state depending on inputs and events
	void updateState(const Input& input) {
		if (settingsOpen) {
			updateSettings(input);
			updateTimeoutClock();
			return;
		}
		if (settingsAvailable() && adjustmentOverlay == AdjustmentOverlay::NONE &&
				(input.openSettings || (state == GameState::WAIT && input.timeout))) {
			draftPreset = preset;
			draftCustomSettings = customSettings;
			settingsPage = SettingsPage::PRESETS;
			touchSetup = TouchSetup::MENU;
			touchNotice = "";
			settingsOpen = true;
			updateTimeoutClock();
			return;
		}

		// keep timeout limits and warnings active behind an adjustment overlay
		if (state == GameState::TIMEOUT && (adjustmentOverlay != AdjustmentOverlay::NONE || input.openOverlay != AdjustmentOverlay::NONE)) {
			updateAdjustmentOverlay(input);
			updateTimeoutClock();
			return;
		}

		switch (state) {
			// start the first lineup from the ready screen
			case GameState::WAIT:
				if (input.primary) {
					period = 1;
					beginLineup();
					rollingWhistle();
				}
			break;

			// accept lineup shortcuts, warnings, and the transition into a jam
			case GameState::LINEUP: {
				const bool fiveSecondShortcutAvailable = periodClock.paused() || jam == 0 || periodClock.remainingMs() < LINEUP_MS;
				// safety lock: ignore the start button during the first second of lineup
				const bool lineupSafetyActive = millis() - lineupStartedAt < LINEUP_SAFETY_MS;
				if (input.timeout) {
					beginOfficialTimeout();
				} else if ((input.swipeDown || input.previous || input.fiveSecondLineup) && lineupClock.remainingMs() > 5000 && fiveSecondShortcutAvailable) {
					lineupClock.setRemaining(5000);
				} else if (input.primary && !lineupSafetyActive) {
					if (lineupClock.remainingMs() > 5000 && fiveSecondShortcutAvailable) {
						lineupClock.setRemaining(5000);
					} else {
						lineupClock.finish();
					}
				}

				if (state != GameState::LINEUP) break;
				if (periodClock.done() && !overtime && !resumeJam) {
					finishPeriod();
				} else if (lineupClock.justReachedSecond(6) || lineupClock.justReachedSecond(5) || lineupClock.justReachedSecond(4) || lineupClock.justReachedSecond(3) || lineupClock.justReachedSecond(2) || lineupClock.justReachedSecond(1)) { // FIXME find a more elegant way to check this
					timeWarningSignal();
				}

				if (state == GameState::LINEUP && lineupClock.done()) {
					state = GameState::JAM;
					if (resumeJam) {
						jamClock.setDuration(interruptedJamMs);
						resumeJam = false;
					} else {
						jamClock.setDuration(suddenScoring && !overtime ? SUDDEN_SCORING_JAM_MS : settings.jamSeconds * 1000UL);
						++jam;
					}
					interruptedJamMs = 0;
					jamClock.start();
					periodClock.start();
					jamStartSignal();
				}
				break;
			}

			// handle jam controls, final warning, and the next state
			case GameState::JAM:
				if (input.timeout) {
					beginOfficialTimeout();
				} else if (input.primary && !overtime && jamClock.elapsedMs() >= 3000) {
					// the injury call may come during the following lineup
					if (settings.jrda) interruptedJamMs = jamClock.remainingMs();
					jamClock.finish();
				}

				if (!jamClock.done() && jamClock.justReachedSecond(5)) {
					timeWarningSignal();
				}

				if (state == GameState::JAM && jamClock.done()) {
					remainingAtJamEnd = periodClock.remainingMs();
					if (periodClock.done()) {
						finishPeriod();
					} else {
						beginLineup();
						jamEndSignal();
					}
				}
			break;

			case GameState::TIMEOUT:
				if (preset != Preset::SEVENS && (input.next || input.previous)) {
					clearPendingTimeoutSelection();
					// don't let an already elapsed team timeout end the interruption
					// while cycling past it to reach Injury
					const bool injuryAvailable = canSelectInjury();
					const int modes = injuryAvailable ? 4 : 3;
					const int step = input.next ? 1 : modes - 1;
					do {
						timeoutMode = static_cast<TimeoutMode>((static_cast<int>(timeoutMode) + step) % modes);
					} while (timeoutMode == TimeoutMode::TEAM && (settings.timeoutCount == 0 ||
						(injuryAvailable && timeoutClock.elapsedMs() >= settings.timeoutSeconds * 1000UL)));
					activeTimeoutMs = settings.timeoutSeconds * 1000UL;
				}
				if (timeoutMode != TimeoutMode::TEAM && input.primary) resumeFromTimeout();
				else updateTimeoutClock();
			break;

			// start period two and restore both teams' reviews
			case GameState::HALFTIME:
				if (input.toggleSuddenScoring && canToggleSuddenScoring()) suddenScoring = !suddenScoring;
				if (input.timeout) {
					beginOfficialTimeout();
				} else if (input.primary) {
					halftimeClock.reset();
					periodClock.setDuration(settings.periodMinutes * 60000UL);
					periodZeroWarningSent = false;
					lineupClock.setDuration(LINEUP_MS);
					++period;
					jam = 0;
					overtime = false;
					reviewAvailable[0] = reviewAvailable[1] = true;
					reviewRetained[0] = reviewRetained[1] = false;
					beginLineup();
				}
			break;

			// reset the game or start an overtime lineup from the final screen
			case GameState::END:
				if (input.timeout) {
					beginOfficialTimeout();
				} else if (input.primary) {
					resetGame();
					rollingWhistle();
				} else if (input.previous || input.startOvertimeJam) {
					overtime = true;
					lineupClock.setDuration(OVERTIME_LINEUP_MS);
					beginLineup();
					rollingWhistle();
				}
			break;
		}
	};

	// draw centered text using the original counter clock pixel font
	void drawCounterClockText(const char* text, int y, uint16_t color, int size) {
		canvas.setFont(&CounterClockFont);
		canvas.setTextSize(size);
		canvas.setTextColor(color);

		// FIXME this api does not center the CounterClockFont properly
		// canvas.settextdatum(middle_center);
		// canvas.drawstring(text, canvas.width() / 2, y);
		// this is a workaround:
		canvas.setTextDatum(middle_left);
		canvas.drawString(text, (canvas.width()-canvas.textWidth(text, &CounterClockFont))/2+(size*3-2), y); // screen is 466x466
	};

	// draw a centered status label using the readable system pixel font
	void drawStatusText(const char* text, int y, uint16_t color, int size = 2) {
		canvas.setFont(&fonts::Font8x8C64);
		canvas.setTextSize(size);
		canvas.setTextColor(color);
		canvas.setTextDatum(middle_center);
		canvas.drawString(text, canvas.width() / 2, y);
	};

	// format milliseconds as a ceiling-rounded mm:ss clock
	void drawClock(uint32_t milliseconds, int y, uint16_t color, int size) {
		const uint32_t seconds = (milliseconds + 999) / 1000;
		char text[12];
		snprintf(text, sizeof(text), "%02lu:%02lu", static_cast<unsigned long>(seconds / 60), static_cast<unsigned long>(seconds % 60));
		drawCounterClockText(text, y, color, size);
	};

	// draw battery icon
	constexpr int BATTERY_WIDTH = 34;
	int batteryFillWidth() {
		return map(batteryLevel, 0, 100, 0, BATTERY_WIDTH - 10);
	}

	uint16_t batteryColor() {
		if (charging) return COLOR_MINT;
		return batteryLevel < 15 ? RED : (batteryLevel < 50 ? COLOR_ORANGE : COLOR_MINT);
	}

	void drawBatteryIcon(bool blinkOn) {
		constexpr int width = BATTERY_WIDTH;
		constexpr int height = 16;
		constexpr int boltWidth = 12;
		constexpr int boltHeight = 20;
		constexpr int gap = 4;
		const int totalWidth = width + (charging ? gap + boltWidth : 0);
		const int x = (canvas.width() - totalWidth) / 2;
		constexpr int y = 30;

		const uint16_t color = batteryColor();
		if (color == RED && blinkOn) return;

		canvas.drawRoundRect(x, y, width - 4, height, 3, color);
		canvas.fillRoundRect(x + width - 4, y + 4, 4, height - 8, 1, color);

		// fill the icon proportionally to the reported charge
		const int fillWidth = batteryFillWidth();
		if (fillWidth > 0) {
			canvas.fillRect(x + 3, y + 3, fillWidth, height - 6, color);
		}

		if (charging) {
			canvas.drawBitmap(x + width + gap, y + (height - boltHeight) / 2, charging_bolt, boltWidth, boltHeight, YELLOW);
		}
	};

	// draw bitmap with position, scale, color
	void drawBitmap(int x, int y, const unsigned char* bitmap, int width, int height, int scale, uint16_t color) {
		const int bytesPerRow = (width + 7) / 8;
		for (int row = 0; row < height; ++row) {
			for (int column = 0; column < width; ++column) {
				const uint8_t value = pgm_read_byte(bitmap + row * bytesPerRow + column / 8);
				if (value & (0x80 >> (column & 7))) {
					canvas.fillRect(x + column * scale, y + row * scale, scale, scale, color);
				}
			}
		}
	};

	// draw settings button
	void drawSettingButton(HoldTarget button, int x, int y) {
		const bool pressed = pressedTarget == button;
		canvas.fillCircle(x, y, 25, pressed ? COLOR_MINT : COLOR_DARK);
		canvas.fillCircle(x, y, pressed ? 21 : 23, pressed ? 0x01E5 : 0x1082);
	}

	// keep the hold feedback visible even when a finger covers the button
	void drawHoldProgress(int progress) {
		const char* label = "";
		switch (pressedTarget) {
			case HoldTarget::VOLUME: label = "VOLUME"; break;
			case HoldTarget::VIBRATION: label = "VIBRATION"; break;
			case HoldTarget::BRIGHTNESS: label = "BRIGHTNESS"; break;
			case HoldTarget::SETTINGS: label = "SETTINGS"; break;
			case HoldTarget::SUDDEN_SCORING:
				if (touchHoldHandled) label = suddenScoring ? "SCORING ON" : "SCORING OFF";
				else label = suddenScoring ? "HOLD TO DISABLE" : "HOLD TO ENABLE";
				break;
			case HoldTarget::LEFT_TIMEOUT: label = "LEFT TIMEOUT"; break;
			case HoldTarget::RIGHT_TIMEOUT: label = "RIGHT TIMEOUT"; break;
			case HoldTarget::LEFT_REVIEW: label = "LEFT REVIEW"; break;
			case HoldTarget::RIGHT_REVIEW: label = "RIGHT REVIEW"; break;
			case HoldTarget::PERIOD_CLOCK: label = "PERIOD CLOCK"; break;
			case HoldTarget::GAME_NUMBERS: label = "PERIOD / JAM"; break;
			case HoldTarget::RTC_TIME: label = "REAL TIME"; break;
			case HoldTarget::NONE: return;
		}
		drawStatusText(label, 35, COLOR_MINT, 1);
		constexpr int width = 100;
		const int x = (canvas.width() - width) / 2;
		canvas.fillRect(x, 46, width, 4, COLOR_DARK);
		if (progress) canvas.fillRect(x, 46, progress, 4, COLOR_MINT);
	}

	// brightness icon
	void drawBrightnessIcon() {
		constexpr int x = BRIGHTNESS_X;
		constexpr int y = BRIGHTNESS_Y;
		for (int sign : {-1, 1}) {
			canvas.fillRect(x - 1, y + sign * 13 - 2, 3, 5, COLOR_MINT);
			canvas.fillRect(x + sign * 13 - 2, y - 1, 5, 3, COLOR_MINT);
			for (int i = 8; i <= 10; ++i) {
				canvas.fillRect(x + i - 1, y + sign * i - 1, 3, 3, COLOR_MINT);
				canvas.fillRect(x - i - 1, y + sign * i - 1, 3, 3, COLOR_MINT);
			}
		}
		canvas.fillCircle(x, y, 8, COLOR_MINT);
		if (brightness != Brightness::FULL) {
			canvas.fillCircle(x, y, 6, BLACK);
			if (brightness == Brightness::MEDIUM) {
				canvas.fillArc(x, y, 6, 0, 90, 270, COLOR_MINT);
			}
		}
	}

	// draw the current tone and vibration toggle states
	void drawFeedbackIcons() {
		constexpr int iconScale = 2;
		constexpr int toneWidth = 18;
		constexpr int buzzWidth = 17;
		constexpr int iconHeight = 16;
		const auto* toneIcon = volume == Volume::MUTED ? tone_off : volume == Volume::NORMAL ? tone_normal : tone_on;
		const uint16_t toneColor = volume == Volume::MUTED ? COLOR_GRAY : COLOR_MINT;
		const uint16_t buzzColor = buzzEnabled ? COLOR_MINT : COLOR_GRAY;

		drawSettingButton(HoldTarget::VOLUME, VOLUME_X, TOP_BUTTON_Y);
		drawSettingButton(HoldTarget::VIBRATION, BUZZ_X, TOP_BUTTON_Y);
		drawSettingButton(HoldTarget::BRIGHTNESS, BRIGHTNESS_X, BRIGHTNESS_Y);
		drawBrightnessIcon();
		if (settingsAvailable()) {
			drawSettingButton(HoldTarget::SETTINGS, BUZZ_X, BRIGHTNESS_Y);
			drawBitmap(BUZZ_X - 16, BRIGHTNESS_Y - 16, wrench, 16, 16, 2, COLOR_MINT);
		}
		drawBitmap(VOLUME_X - toneWidth, TOP_BUTTON_Y - iconHeight, toneIcon, toneWidth, iconHeight, iconScale, toneColor);
		drawBitmap(BUZZ_X - buzzWidth, TOP_BUTTON_Y - iconHeight, buzz_on, buzzWidth, iconHeight, iconScale, buzzColor);
		if (!buzzEnabled) {
			drawBitmap(BUZZ_X - buzzWidth, TOP_BUTTON_Y - 1, buzz_off, buzzWidth, 1, iconScale, COLOR_PINK);
		}
	}

	void drawInfinity(int x, int y, int scale, uint16_t color) {
		drawBitmap(x - 13 * scale / 2, y - 7 * scale / 2, infinity_icon, 13, 7, scale, color);
	}

	// draw remaining timeouts and review
	void drawTeamIndicators(int x, int direction, int team, bool blinkOn) {

		// determine if pending timeout or review (should blink)
		const bool teamTimeoutSelected = state == GameState::TIMEOUT && pendingSelection && timeoutMode == TimeoutMode::TEAM && reviewTeam == team;
		const bool reviewSelected = state == GameState::TIMEOUT && pendingSelection && timeoutMode == TimeoutMode::REVIEW && reviewTeam == team;
		constexpr int iconScale = 3;
		constexpr int iconSize = 9 * iconScale;
		const int iconX = x - iconSize / 2;
		const bool holdingTimeout = pressedTarget == (team == 0 ? HoldTarget::LEFT_TIMEOUT : HoldTarget::RIGHT_TIMEOUT);
		const bool holdingReview = pressedTarget == (team == 0 ? HoldTarget::LEFT_REVIEW : HoldTarget::RIGHT_REVIEW);

		// draw all available timeouts, blinking the pending one
		const int remaining = remainingTimeouts(team);
		const bool unlimited = remaining == UNLIMITED_TIMEOUTS;
		const int markers = unlimited ? 1 : remaining;
		for (int i = 0; i < markers; ++i) {
			// the lowest visible timeout is the one currently being consumed
			const bool blinkThisTimeout = teamTimeoutSelected && i == markers - 1;
			if (holdingTimeout || !blinkThisTimeout || blinkOn) {
				const uint16_t color = holdingTimeout ? COLOR_MINT : COLOR_DARK;
				drawBitmap(iconX, 150 + i * 48, timeout, 9, 9, iconScale, color);
				if (unlimited) drawInfinity(x, 191, 2, color);
			}
		}

		// draw an available or pending review with its current outcome
		if (canSelectReview(team) && (holdingReview || !reviewSelected || blinkOn)) {
			const bool retainedState = reviewSelected ? pendingReviewRetained : reviewRetained[team];
			const uint16_t reviewColor = reviewSelected ? (retainedState ? COLOR_MINT : COLOR_ORANGE) : COLOR_DARK;
			drawBitmap(iconX, 294, retainedState ? retained : review, 9, 9, iconScale, holdingReview ? COLOR_MINT : reviewColor);
		}

		/* FIXME: home / guest? team names from crg?
		canvas.setFont(&fonts::Font8x8C64);
		canvas.setTextSize(1);
		canvas.setTextColor(COLOR_DARK);
		canvas.setTextDatum(middle_center);
		canvas.drawstring(direction < 0 ? "a" : "b", x, 365); // a or b
		*/
	};

	// draw the hardware rtc time and a small clock symbol
	void drawRtcTime() {
		// clock icon
		constexpr int iconX = 180;
		constexpr int y = 420;
		canvas.drawCircle(iconX, y, 11, COLOR_DARK);
		canvas.drawLine(iconX, y, iconX, y - 6, COLOR_DARK);
		canvas.drawLine(iconX, y, iconX + 5, y + 3, COLOR_DARK);

		// hh:mm
		canvas.setFont(&CounterClockFont);
		canvas.setTextSize(5);
		canvas.setTextColor(pressedTarget == HoldTarget::RTC_TIME ? COLOR_MINT : COLOR_GRAY);
		canvas.setTextDatum(middle_left);
		canvas.drawString(rtcText, iconX + 18, y+2);
	};

	// all adjustment and navigation icons are seven pixels wide
	void drawControlIcon(int x, int y, const unsigned char* icon, int height, int scale, uint16_t color) {
		drawBitmap(x - 7 * scale / 2, y - height * scale / 2, icon, 7, height, scale, color);
	}

	void drawMenuIcon(int x, int y, int width, const unsigned char* icon, int height) {
		canvas.fillRoundRect(x - width / 2, y - 25, width, 50, 14, COLOR_DARK);
		drawControlIcon(x, y, icon, height, 4, COLOR_MINT);
	}

	void drawMenuButton(int x, int y, int width, const char* text, uint16_t color) {
		canvas.fillRoundRect(x - width / 2, y - 25, width, 50, 14, COLOR_DARK);
		canvas.setFont(&fonts::Font8x8C64);
		canvas.setTextDatum(middle_center);
		canvas.setTextSize(2);
		canvas.setTextColor(color);
		canvas.drawString(text, x, y);
	}

	void drawMenuHeader(const char* section, const char* title) {
		drawStatusText(section, 44, COLOR_GRAY, 2);
		drawStatusText(title, MENU_TITLE_Y, WHITE);
		if (settingsOpen && touchSetup == TouchSetup::MENU) {
			drawMenuIcon(MENU_CENTER - MENU_NAV_OFFSET, MENU_TITLE_Y, 54, left, 5);
			drawMenuIcon(MENU_CENTER + MENU_NAV_OFFSET, MENU_TITLE_Y, 54, right, 5);
		}
	}

	void drawMenuRow(int row, const char* label) {
		const int y = menuRowY(row);
		drawMenuIcon(MENU_MINUS_X, y, 68, minus_icon, 7);
		drawMenuIcon(MENU_PLUS_X, y, 68, plus_icon, 7);
		drawStatusText(label, y - 25, COLOR_MINT, 2);
	}

	void drawMenuActions(bool canCancel) {
		if (canCancel) drawMenuButton(MENU_CENTER - MENU_ACTION_OFFSET, MENU_ACTION_Y, 120, "CANCEL", COLOR_PINK);
		drawMenuButton(MENU_CENTER + (canCancel ? MENU_ACTION_OFFSET : 0), MENU_ACTION_Y, 120, "DONE", COLOR_MINT);
	}

	void drawNumberRow(int row, const char* label, int value, int digits = 2) {
		drawMenuRow(row, label);
		char text[12];
		snprintf(text, sizeof(text), "%0*d", digits, value);
		drawCounterClockText(text, menuRowY(row) + 10, WHITE, 8);
	}

	void drawAdjustmentOverlay() {
		switch (adjustmentOverlay) {
			case AdjustmentOverlay::PERIOD_CLOCK: {
				drawMenuHeader("TIMEOUT", "PERIOD CLOCK");
				const uint32_t seconds = (periodClock.remainingMs() + 999) / 1000;
				drawNumberRow(0, "MINUTES", seconds / 60);
				drawNumberRow(1, "SECONDS", seconds % 60);
				break;
			}
			case AdjustmentOverlay::GAME_NUMBERS:
				drawMenuHeader("TIMEOUT", "GAME NUMBERS");
				drawNumberRow(0, "PERIOD", period, 1);
				drawNumberRow(1, "JAM", jam);
				break;
			case AdjustmentOverlay::RTC_TIME:
				drawMenuHeader("TIMEOUT", "REAL TIME");
				drawNumberRow(0, "HOURS", stagedRtcHour);
				drawNumberRow(1, "MINUTES", stagedRtcMinute);
				break;
			case AdjustmentOverlay::NONE:
				return;
		}
		drawMenuActions(adjustmentOverlay == AdjustmentOverlay::RTC_TIME);
	};

	bool sleepHoldPromptVisible(uint32_t now) {
		return leftButtonStarted && !leftButtonSleepHandled && M5.BtnA.isPressed() &&
			now - leftButtonStartAt >= SLEEP_HOLD_PROMPT_MS;
	}

	// -1 hides the prompt, 0 requests sleep, positive values count down to reset
	int buttonHoldPrompt(uint32_t now) {
		if (resetHold != ResetHold::COUNTING) return sleepHoldPromptVisible(now) ? 0 : -1;
		const uint32_t elapsed = now - resetStartedAt;
		return elapsed < RESET_HOLD_MS ? (RESET_HOLD_MS - elapsed + 999) / 1000 : 1;
	}

	void drawButtonHoldOverlay(int prompt) {
		if (prompt < 0) return;

		canvas.fillRoundRect(42, 186, 382, 94, 18, BLACK);
		canvas.drawRoundRect(42, 186, 382, 94, 18, COLOR_ORANGE);
		if (prompt > 0) {
			char text[24];
			snprintf(text, sizeof(text), "RESET GAME IN %d", prompt);
			drawStatusText(text, 216, COLOR_ORANGE, 2);
			drawStatusText("RELEASE TO CANCEL", 250, WHITE, 2);
		} else {
			drawStatusText("hold button for sleep", 233, COLOR_ORANGE, 2);
		}
	};

	void drawSuddenScoringButton() {
		if (!canToggleSuddenScoring()) return;
		const bool holding = pressedTarget == HoldTarget::SUDDEN_SCORING && !touchHoldHandled;
		const int x = canvas.width() / 2 - 70;
		const uint16_t accent = suddenScoring ? GREEN : COLOR_ORANGE;
		canvas.fillRoundRect(x, 325, 140, 62, 14, suddenScoring ? GREEN : (holding ? COLOR_DARK : BLACK));
		canvas.drawRoundRect(x, 325, 140, 62, 14, holding ? WHITE : accent);
		const uint16_t color = suddenScoring ? BLACK : COLOR_ORANGE;
		drawBitmap(x + 12, 337, suddenScoring ? check : cross, 16, 16, 1, color);
		drawStatusText("SCORING", 367, color);
		canvas.drawString("SUDDEN", x + 81, 345);
	}

	// draw 5 second button when period clock is halted during lineup
	void drawFiveSecondButton() {
		if (state != GameState::LINEUP || adjustmentOverlay != AdjustmentOverlay::NONE) return;
		const bool enabled = periodClock.paused() || jam == 0 || periodClock.remainingMs() < LINEUP_MS;
		if (!enabled) return;

		// box
		canvas.fillRoundRect(FIVE_SECOND_BUTTON_X, FIVE_SECOND_BUTTON_Y, FIVE_SECOND_BUTTON_WIDTH, FIVE_SECOND_BUTTON_HEIGHT, 16, COLOR_ORANGE);

		/* use bitmap instead
		canvas.setFont(&CounterClockFont);
		canvas.setTextSize(5);
		canvas.setTextColor(BLACK);
		canvas.setTextDatum(middle_center);
		canvas.drawString("5", FIVE_SECOND_BUTTON_X + 78, FIVE_SECOND_BUTTON_Y + FIVE_SECOND_BUTTON_HEIGHT / 2);
		*/

		// down arrow bitmap
		drawBitmap(FIVE_SECOND_BUTTON_X + 18, FIVE_SECOND_BUTTON_Y + 6, downto5, 8, 16, 3, BLACK);

	}

	// draw overtime jam button at end of game, starts overtime jam
	void drawOvertimeButton() {
		if (state != GameState::END || adjustmentOverlay != AdjustmentOverlay::NONE) return;

		canvas.fillRoundRect(OVERTIME_JAM_BUTTON_X, OVERTIME_JAM_BUTTON_Y, OVERTIME_JAM_BUTTON_WIDTH, OVERTIME_JAM_BUTTON_HEIGHT, 16, COLOR_PURPLE);
		canvas.setFont(&fonts::Font8x8C64);
		canvas.setTextSize(1);
		canvas.setTextColor(WHITE);
		canvas.setTextDatum(middle_center);
		canvas.drawString("OVERTIME", OVERTIME_JAM_BUTTON_X + OVERTIME_JAM_BUTTON_WIDTH / 2, OVERTIME_JAM_BUTTON_Y + 21);
		canvas.drawString("JAM", OVERTIME_JAM_BUTTON_X + OVERTIME_JAM_BUTTON_WIDTH / 2, OVERTIME_JAM_BUTTON_Y + 40);
	};

	// one step per pixel along the middle of each ring
	// round up so the last segment stays visible until the clock expires
	// long periods need 64 bits
	constexpr int PERIOD_RADIUS = 230;
	constexpr int PHASE_RADIUS = 220;
	constexpr int ringPixels(int radius) {
		return static_cast<int>(2 * PI * radius + 0.5);
	}

	int ringPosition(int radius, uint32_t remainingMs, uint32_t durationMs) {
		if (!durationMs || !remainingMs) return 0;
		const uint64_t scaled = uint64_t(min(remainingMs, durationMs)) * ringPixels(radius);
		return (scaled + durationMs - 1) / durationMs;
	}

	int phaseRingPosition(uint32_t mainTime) {
		switch (state) {
			case GameState::LINEUP:
				return ringPosition(PHASE_RADIUS, mainTime, lineupClock.durationMs());
			case GameState::JAM:
				return ringPosition(PHASE_RADIUS, mainTime, jamClock.durationMs());
			case GameState::TIMEOUT:
				if (timeoutMode != TimeoutMode::TEAM || mainTime >= activeTimeoutMs) return 0;
				return ringPosition(PHASE_RADIUS, activeTimeoutMs - mainTime, activeTimeoutMs);
			default: return 0;
		}
	}

	void drawRing(int radius, int position, uint16_t color) {
		if (!position) return;
		const float endAngle = 359.5f * position / ringPixels(radius);
		canvas.fillArc(canvas.width() / 2, canvas.height() / 2, radius - 4, radius + 4, 270, 270 + endAngle, color);
	}

	void drawTouchSettings() {
		drawMenuHeader("SETTINGS", "TOUCH");
		switch (touchSetup) {
			case TouchSetup::MENU:
				if (M5.Display.touch()) {
					drawMenuButton(MENU_CENTER, 170, 240, "CALIBRATE", COLOR_MINT);
					drawMenuButton(MENU_CENTER, 280, 240, "RESET", COLOR_PINK);
					drawStatusText(touchNotice, 330, WHITE);
				} else {
					drawStatusText("TOUCH UNAVAILABLE", 233, WHITE);
				}
				drawMenuActions(true);
				break;
			case TouchSetup::CAPTURE:
				for (int i = 0; i < 4; ++i) {
					const auto target = TOUCH_TARGETS[i];
					const uint16_t color = i == touchTarget ? COLOR_MINT : COLOR_DARK;
					canvas.drawCircle(target.x, target.y, 13, color);
					canvas.drawFastHLine(target.x - 6, target.y, 13, color);
					canvas.drawFastVLine(target.x, target.y - 6, 13, color);
				}
				drawStatusText("TAP THE GREEN TARGET", 233, WHITE);
				drawStatusText("YELLOW: CANCEL", 378, COLOR_ORANGE);
				break;
			case TouchSetup::PREVIEW:
				drawStatusText("TOUCH TO CHECK ALIGNMENT", 119, WHITE, 1);
				for (const auto& target : TOUCH_TARGETS) canvas.drawCircle(target.x, target.y, 13, COLOR_DARK);
				if (previewDot.x >= 0 && previewDot.y >= 0) {
					canvas.fillCircle(previewDot.x, previewDot.y, 5, COLOR_MINT);
				}
				drawStatusText("BLUE: SAVE", 365, COLOR_MINT);
				drawStatusText("YELLOW: CANCEL", 389, COLOR_ORANGE);
				break;
			case TouchSetup::RESET:
				drawStatusText("RESTORE FACTORY MAPPING?", 233, WHITE);
				drawStatusText("BLUE: RESET", 365, COLOR_MINT);
				drawStatusText("YELLOW: CANCEL", 389, COLOR_ORANGE);
				break;
		}
	}

	void drawSettings() {
		if (settingsPage == SettingsPage::TOUCH) {
			drawTouchSettings();
			return;
		}
		if (settingsPage == SettingsPage::PRESETS) {
			drawMenuHeader("SETTINGS", "PRESETS");
			for (int row = 0; row < PRESET_COUNT; ++row) {
				const bool selected = static_cast<Preset>(row) == draftPreset;
				const int y = menuRowY(row);
				drawMenuButton(MENU_CENTER, y, PRESET_BUTTON_WIDTH, PRESET_LABELS[row], selected ? COLOR_MINT : WHITE);
				if (selected) canvas.drawRoundRect(MENU_CENTER - PRESET_BUTTON_WIDTH / 2, y - 25,
					PRESET_BUTTON_WIDTH, 50, 14, COLOR_MINT);
			}
			drawMenuActions(true);
			return;
		}
		const GameSettings shown = settingsForPreset(draftPreset, draftCustomSettings);
		const bool rulesPage = settingsPage == SettingsPage::RULES;
		drawMenuHeader(PRESET_LABELS[static_cast<int>(draftPreset)], rulesPage ? "RULES" : "CLOCKS");
		if (rulesPage) {
			drawNumberRow(0, "PERIODS", shown.periodCount, 1);
			if (shown.timeoutCount == UNLIMITED_TIMEOUTS) {
				drawMenuRow(1, "TEAM TIMEOUTS");
				drawInfinity(MENU_CENTER, menuRowY(1) + 10, 4, WHITE);
			} else {
				drawNumberRow(1, "TEAM TIMEOUTS", shown.timeoutCount, 1);
			}
			drawMenuButton(MENU_CENTER, menuRowY(2), 266, shown.jrda ? "JRDA: ON" : "JRDA: OFF", shown.jrda ? COLOR_MINT : WHITE);
		} else {
			const char* labels[] = {"PERIOD", "JAM", "TEAM TIMEOUT"};
			const int seconds[] = {shown.periodMinutes * 60, shown.jamSeconds, shown.timeoutSeconds};
			for (int row = 0; row < 3; ++row) {
				drawMenuRow(row, labels[row]);
				drawClock(seconds[row] * 1000UL, menuRowY(row) + 10, WHITE, 8);
			}
		}
		drawMenuActions(true);
		if (draftPreset != Preset::CUSTOM) drawStatusText("EDITS SWITCH TO CUSTOM", 420, COLOR_GRAY, 1);
	}

	uint32_t mainClockMs() {
		switch (state) {
			case GameState::LINEUP: return lineupClock.remainingMs();
			case GameState::JAM: return jamClock.remainingMs();
			case GameState::TIMEOUT: return timeoutClock.elapsedMs();
			case GameState::HALFTIME: return halftimeClock.elapsedMs();
			default: return 0;
		}
	}

	// compare against the last frame actually sent, including changes during throttling
	struct DisplayFrame {
		GameState phase = state;
		TimeoutMode mode = timeoutMode;
		AdjustmentOverlay editor = adjustmentOverlay;
		bool menu = settingsOpen;
		int prompt = -1;
		uint32_t periodSeconds = 0;
		int periodRing = ringPosition(PERIOD_RADIUS, periodClock.remainingMs(), periodClock.durationMs());
		int phaseRing = 0;
		int periodNumber = period, jamNumber = jam;
		SettingsPage page = SettingsPage::PRESETS;
		TouchSetup calibration = TouchSetup::MENU;
		int calibrationTarget = 0;
		TouchPosition dot{-1, -1};
		const char* notice = nullptr;
		Preset selectedPreset = Preset::WFTDA;
		GameSettings values;
		int hour = 0, minute = 0;
		uint32_t seconds = 0, resumeMs = 0;
		bool extra = false, scoring = false, jrda = false;
		int timeouts[2]{}, selectedTeam = -1;
		bool reviews[2]{}, retainedReviews[2]{}, pendingRetained = false;
		Volume sound{};
		Brightness light{};
		bool vibration = false, pluggedIn = false, blink = false;
		uint16_t batteryTint = 0;
		int batteryFill = 0;
		char rtc[sizeof(rtcText)]{};
		HoldTarget target = HoldTarget::NONE;
		int holdProgress = 0;
		bool holdHandled = false;
		bool operator==(const DisplayFrame&) const = default;
	};

	DisplayFrame displayFrame(uint32_t now, uint32_t mainTime) {
		DisplayFrame frame;
		frame.prompt = buttonHoldPrompt(now);
		// rings remain visible behind both menus; hidden digits need no refresh
		frame.phaseRing = phaseRingPosition(mainTime);
		if (!settingsOpen && (adjustmentOverlay == AdjustmentOverlay::NONE ||
				adjustmentOverlay == AdjustmentOverlay::PERIOD_CLOCK)) {
			frame.periodSeconds = periodClock.remainingSecondsCeil();
		}
		if (settingsOpen) {
			frame.page = settingsPage;
			if (settingsPage == SettingsPage::TOUCH) {
				frame.calibration = touchSetup;
				frame.calibrationTarget = touchTarget;
				frame.dot = previewDot;
				frame.notice = touchNotice;
			}
			frame.selectedPreset = draftPreset;
			frame.values = settingsForPreset(draftPreset, draftCustomSettings);
			return frame;
		}
		if (adjustmentOverlay != AdjustmentOverlay::NONE) {
			frame.hour = stagedRtcHour;
			frame.minute = stagedRtcMinute;
			return frame;
		}
		frame.seconds = (mainTime + 999) / 1000;
		frame.extra = overtime;
		frame.scoring = suddenScoring;
		frame.jrda = settings.jrda;
		if (resumeJam || timeoutMode == TimeoutMode::INJURY) frame.resumeMs = interruptedJamMs;
		for (int team = 0; team < 2; ++team) {
			frame.timeouts[team] = remainingTimeouts(team);
			frame.reviews[team] = canSelectReview(team);
			frame.retainedReviews[team] = reviewRetained[team];
		}
		if (pendingSelection) frame.selectedTeam = reviewTeam;
		frame.pendingRetained = pendingReviewRetained;
		frame.sound = volume;
		frame.light = brightness;
		frame.vibration = buzzEnabled;
		frame.pluggedIn = charging;
		if (pressedTarget == HoldTarget::NONE) {
			frame.batteryFill = batteryFillWidth();
			frame.batteryTint = batteryColor();
		} else {
			frame.target = pressedTarget;
			frame.holdHandled = touchHoldHandled;
			const uint32_t duration = holdDurationMs();
			frame.holdProgress = 100 * min(now - holdStartedAt, duration) / duration;
		}
		frame.blink = (pendingSelection || frame.batteryTint == RED) && now % 1000 >= 500;
		strcpy(frame.rtc, rtcText);
		return frame;
	}

	void drawRings(const DisplayFrame& frame) {
		drawRing(PERIOD_RADIUS, frame.periodRing, COLOR_PINK);
		drawRing(PHASE_RADIUS, frame.phaseRing, statusColor());
	}

	// draw current screen frame
	void drawScreen() {
		static DisplayFrame previous;
		static bool haveFrame = false;
		static uint16_t lastFlash = 0;
		const uint32_t now = millis();
		if (pressedTarget == HoldTarget::NONE && now - lastDrawAt < 80) return;

		if (!settingsOpen && adjustmentOverlay == AdjustmentOverlay::NONE &&
				resetHold != ResetHold::COUNTING && now < screenFlashUntil) {
			if (!haveFrame && lastFlash == screenFlashColor) return;
			canvas.fillScreen(screenFlashColor);
			canvas.pushSprite(0, 0);
			lastDrawAt = now;
			lastFlash = screenFlashColor;
			haveFrame = false;
			return;
		}

		const uint32_t mainTime = mainClockMs();
		const DisplayFrame frame = displayFrame(now, mainTime);
		if (haveFrame && frame == previous) return;
		previous = frame;
		haveFrame = true;
		lastDrawAt = now;
		if (settingsOpen || adjustmentOverlay != AdjustmentOverlay::NONE) {
			canvas.fillScreen(BLACK);
			if (settingsOpen) drawSettings();
			else drawAdjustmentOverlay();
			drawRings(frame);
			drawButtonHoldOverlay(frame.prompt);
			canvas.pushSprite(0, 0);
			return;
		}

		// background and rings
		canvas.fillScreen(BLACK);
		drawRings(frame);

		// text anchor is middle (v) and center (h)
		canvas.setTextDatum(middle_center);

		// draw the period and jam number
		char top[20];
		const bool showSS = suddenScoring && !overtime && state != GameState::HALFTIME;
		snprintf(top, sizeof(top), "P%d  JAM %02d%s", period, jam, showSS ? "  SS" : "");
		const uint16_t headerColor = showSS ? COLOR_ORANGE : COLOR_GRAY;
		drawCounterClockText(top, 72, pressedTarget == HoldTarget::GAME_NUMBERS ? COLOR_MINT : headerColor, 5);

		// draw the period clock
		drawClock(periodClock.remainingMs(), 128, pressedTarget == HoldTarget::PERIOD_CLOCK ? COLOR_MINT : COLOR_GRAY, 8);

		// draw the main clock or the ready/final label
		if (state == GameState::WAIT || state == GameState::END) {
			drawCounterClockText(state == GameState::WAIT ? "READY" : "00:00", 235, statusColor(), 14);
		} else {
			drawClock(mainTime, 235, statusColor(), 14);
		}

		// draw the current status label
		const bool showResume = (state == GameState::TIMEOUT && timeoutMode == TimeoutMode::INJURY) || (state == GameState::LINEUP && resumeJam);
		drawStatusText(statusLabel(), showResume ? 286 : 300, statusColor(), 2);
		if (state == GameState::WAIT) {
			drawStatusText(COUNTERCLOCK_VERSION, VERSION_Y, COLOR_DARK, 2);
		}
		if (showResume) {
			const unsigned seconds = (interruptedJamMs + 999) / 1000;
			char resume[20];
			snprintf(resume, sizeof(resume), "RESUME %02u:%02u", seconds / 60, seconds % 60);
			drawStatusText(resume, 308, COLOR_MINT);
		}

		// draw timeut / review indicators
		drawTeamIndicators(TEAM_LEFT_X, -1, 0, frame.blink);
		drawTeamIndicators(TEAM_RIGHT_X, 1, 1, frame.blink);

		if (pressedTarget == HoldTarget::NONE) drawBatteryIcon(frame.blink);
		else drawHoldProgress(frame.holdProgress);

		// feedback toggle icons
		drawFeedbackIcons();

		// realtime clock
		drawRtcTime();

		// 5s (when clock halted) and otj button (end of game)
		drawFiveSecondButton();
		drawOvertimeButton();
		drawSuddenScoringButton();

		drawButtonHoldOverlay(frame.prompt);

		// push to canvas
		canvas.pushSprite(0, 0);
	};

	// show splash screen, rolling whistle
	void showSplashScreen() {
		canvas.fillScreen(BLACK);
		canvas.setTextDatum(middle_center);
		drawCounterClockText("COUNTER", 190, COLOR_PINK, 11);
		drawCounterClockText("CLOCK", 280, COLOR_PURPLE, 11);
		canvas.pushSprite(0, 0);
		rollingWhistle();
		const uint32_t splashEndsAt = millis() + 1500;
		while (millis() < splashEndsAt) {
			updateFeedback();
			delay(100);
		}
	};

	// give time warning when period clock is down during jam
	void periodZeroWarning() {
		if (state == GameState::JAM && periodClock.done() && !periodZeroWarningSent) {
			periodZeroWarningSent = true;
			queueFeedback(FeedbackSignal::TIME_WARNING);
		}
	};

}

// initialize hardware, the display canvas, and the initial game state
void setup() {

	// initial delay to avoid power rail stress after cold boot
	delay(250);

	auto config = M5.config();
	config.internal_imu = false; // skip motion sensing while keeping the rtc enabled
	config.output_power = false; // disable the unused grove 5v output
	config.internal_spk = true;
	M5.begin(config);
	Serial.begin(115200);
	loadSettings();

	// set initial brightness, delay to avoid power stress
	M5.Display.setBrightness(static_cast<uint8_t>(brightness));
	delay(100);

	// Initialize M5PM1
	pm1.begin(&M5.In_I2C, M5PM1_DEFAULT_ADDR, M5PM1_I2C_FREQ_100K);
	pm1.setSingleResetDisable(false);

	// give the audio hardware time to stabilize before the splash whistle
	if (applySpeakerVolume()) delay(100);

	// create the full-screen sprite used for flicker-free drawing
	M5.Display.setRotation(0);
	loadTouchCalibration();
	canvas.setColorDepth(16);
	canvas.createSprite(M5.Display.width(), M5.Display.height());
	canvas.setTextWrap(false);

	showSplashScreen();
	resetGame();
	updateDisplayStatus();
	drawScreen();
}

// update hardware, clocks, game logic, feedback, and the display
void loop() {
	M5.update();

	// advance clocks
	periodClock.update();
	jamClock.update();
	lineupClock.update();
	timeoutClock.update();
	halftimeClock.update();

	// get inputs
	const Input input = readInput();
	if (input.reset) {
		resetGame();
		screenFlashUntil = 0;
		queuedFeedbackSignal = queuedFeedbackSignal2 = FeedbackSignal::NONE;
		startFeedback(FeedbackSignal::NONE);
		M5.Speaker.stop();
		M5.Power.setVibration(0);
	}
	if (input.sleep) {
		enterL1Sleep();
	}

	// warning when period clock is down while jam is running
	periodZeroWarning();

	// toggle tone / vibration feedback
	updateFeedbackSettings(input);

	// activate T and O touch toggles during timeout
	updateTeamIconControls(input);

	// process game related inputs
	updateState(input);

	// execute tone / vibration feedback
	updateFeedback();

	// update screen
	updateDisplayStatus();
	drawScreen();

	delay(50); // ~20 tics per second
}
