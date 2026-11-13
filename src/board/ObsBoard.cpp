// ESP32 board services for Rrobs.
//
// A trimmed version of Rrptr's src/board/esp32/ESP32Board.cpp (commit 940fe8c,
// MIT; see NOTICE.md): the radio SPI bus, battery reading and wake() are kept;
// light sleep, OTA and the console hooks are dropped because an observer keeps
// Wi-Fi up and never sleeps.

#include "board/Board.h"

#include <esp_system.h>

class ObsBoard : public Board {
public:
	void begin() override {
		Board::begin();
		wake_sem = xSemaphoreCreateBinary();
	}
	SPIClass& radio_spi(uint8_t index) override;
	uint16_t battery_mv() override;
	void idle(uint32_t max_ms) override {
		if (!wake_sem) { delay(max_ms); return; }
		xSemaphoreTake(wake_sem, pdMS_TO_TICKS(max_ms));
	}
	void reboot() override { esp_restart(); }
	const char* reset_reason() override;

	SemaphoreHandle_t wake_sem = nullptr;
};

static ObsBoard obs_board;
Board& board = obs_board;

// The radio gets its own SPI host; the default SPI (FSPI) is left free
static SPIClass radio0_spi(HSPI);

SPIClass& ObsBoard::radio_spi(uint8_t index) {
	(void)index;
	// A bus handed to RadioLib must already be running
	static bool started = false;
	if (!started) {
		radio0_spi.begin(RADIO0_SCK, RADIO0_MISO, RADIO0_MOSI);
		started = true;
	}
	return radio0_spi;
}

uint16_t ObsBoard::battery_mv() {
#if BOARD_VBAT >= 0
#if defined(BOARD_VBAT_EN)
	// The enable's polarity differs between board revisions, so take it from the
	// pin's resting level. Released afterwards so the divider draws nothing.
	pinMode(BOARD_VBAT_EN, INPUT);
	int resting = digitalRead(BOARD_VBAT_EN);
	pinMode(BOARD_VBAT_EN, OUTPUT);
	digitalWrite(BOARD_VBAT_EN, resting == HIGH ? LOW : HIGH);
	delay(10);
#endif
	uint32_t sum = 0;
	for (int i = 0; i < 4; i++) sum += analogReadMilliVolts(BOARD_VBAT);
#if defined(BOARD_VBAT_EN)
	pinMode(BOARD_VBAT_EN, INPUT);
#endif
	return (uint16_t)((sum / 4.0f) * BOARD_VBAT_DIVIDER * _vbat_calibration + 0.5f);
#else
	return 0;
#endif
}

// Called from the radio interrupt, which runs from IRAM
void IRAM_ATTR Board::wake() {
	SemaphoreHandle_t sem = obs_board.wake_sem;
	if (!sem) return;
	if (xPortInIsrContext()) {
		BaseType_t woken = pdFALSE;
		xSemaphoreGiveFromISR(sem, &woken);
		if (woken) portYIELD_FROM_ISR();
	} else {
		xSemaphoreGive(sem);
	}
}

const char* ObsBoard::reset_reason() {
	switch (esp_reset_reason()) {
	case ESP_RST_POWERON:   return "power on";
	case ESP_RST_EXT:       return "reset pin";
	case ESP_RST_SW:        return "software";
	case ESP_RST_PANIC:     return "panic";
	case ESP_RST_INT_WDT:
	case ESP_RST_TASK_WDT:
	case ESP_RST_WDT:       return "watchdog";
	case ESP_RST_BROWNOUT:  return "brownout";
	default:                return "other";
	}
}
