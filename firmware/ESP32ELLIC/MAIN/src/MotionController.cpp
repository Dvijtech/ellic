#include "MotionController.h"
#include <math.h>

namespace {
const float COMP_GAIN      = 0.0f;  // 0 = выкл, 1 = полная компенсация
const float LEFT_FRONT_DEG = 265.4f;  // raw вала, когда ЛЕВАЯ каретка в крайнем ПЕРЕДНЕМ положении (замерить)
// пол-хода 175 мм / длина окружности колеса (24" с резиной 2.0 ≈ 600 мм) × 6.33
const float COMP_K = (350.0f / 2.0f) / (PI * 600.0f) * 6.33f;   // ≈ 0.588 оборота мотора
}

MotionController::MotionController()
    : _initialized(false),
      _previousContinuousAngle(0.0f),
      _valDelta(0.0f),
      _leftWheelDelta(0.0f),
      _rightWheelDelta(0.0f),
      _leftBrake(false),
      _rightBrake(false),
      _inTurnZone(false),
      _mode(MotionMode::CALM) {}

void MotionController::begin() {
          
    _turnHold = 0;

    _initialized = false;
    _previousContinuousAngle = 0.0f;
    _valDelta = 0.0f;
    _leftWheelDelta = 0.0f;
    _rightWheelDelta = 0.0f;
    _leftBrake = false;
    _rightBrake = false;
    _inTurnZone = false;
    _mode = MotionMode::CALM;
}

// Раздел 8.1: зоны 170..190 и 350..360/0..10 при TURN_ZONE_DEG = 10.0
bool MotionController::isInTurnZone(float angleDeg) {
    float a = fmodf(angleDeg, 360.0f);
    if (a < 0.0f) a += 360.0f;

    bool zoneAt180 = (a >= (180.0f - TURN_ZONE_DEG)) && (a <= (180.0f + TURN_ZONE_DEG));
    bool zoneAt0   = (a >= (360.0f - TURN_ZONE_DEG)) || (a <= TURN_ZONE_DEG);

    return zoneAt180 || zoneAt0;
}

bool MotionController::isDeadZone(float angleDeg) {
    float a = fmodf(angleDeg, 360.0f);
    if (a < 0.0f) a += 360.0f;
    return fabsf(a - 180.0f) <= DEAD_ZONE_DEG || a <= DEAD_ZONE_DEG || a >= 360.0f - DEAD_ZONE_DEG;
}

void MotionController::update(float rawAngleDeg, float continuousAngleDeg,
                               bool leftBrake, bool rightBrake) {
    _leftBrake = leftBrake;
    _rightBrake = rightBrake;

    // Раздел 6.2 + "поведение при первом запуске":
    // на первом цикле управления предыдущего значения ещё нет,
    // поэтому ValDelta принудительно = 0, а точка отсчёта фиксируется.
    if (!_initialized) {
        _previousContinuousAngle = continuousAngleDeg;
        _valDelta = 0.0f;
        _initialized = true;
    } else {
        _valDelta = (continuousAngleDeg - _previousContinuousAngle )* ENCODER_SIGN;
        _previousContinuousAngle = continuousAngleDeg;
    }

    _inTurnZone = isInTurnZone(rawAngleDeg);

// Раздел 8.2: порядок проверок фиксирован.
    // Поворот включается, только если ровно один тормоз удержан >= 2 циклов подряд.
    _turnHold = (leftBrake != rightBrake) ? (uint8_t)min(_turnHold + 1, 255) : 0;
    bool turnConfirmed = (_turnHold >= 2);      // ≈ 0.3–0.6 с при периоде 300 мс

    if (leftBrake && rightBrake) {
        // 1. BOTH BRAKES
        _mode = MotionMode::CALM;
        _leftWheelDelta = 0.0f;
        _rightWheelDelta = 0.0f;

    } else if (!leftBrake && !rightBrake) {
        // 2. NO BRAKES -> NORMAL MOTION (раздел 7)
        _mode = MotionMode::NORMAL;
    ///    float base = _valDelta * MOTOR_GEAR_RATIO / 360.0f;
        // доля пути вала за цикл вне мёртвых зон (8 отсчётов вдоль пути)
        float rawPrev = rawAngleDeg - _valDelta * ENCODER_SIGN;
        int freeCnt = 0;
        for (int i = 0; i < 8; i++) {
            if (!isDeadZone(rawPrev + (rawAngleDeg - rawPrev) * (i + 0.5f) / 8.0f)) freeCnt++;
        }
        float base = _valDelta * MOTOR_GEAR_RATIO / 360.0f * (freeCnt / 8.0f);

        _leftWheelDelta  = base * LEFT_WHEEL_SIGN;
        _rightWheelDelta = base * RIGHT_WHEEL_SIGN;

        float th0 = (rawAngleDeg - _valDelta * ENCODER_SIGN - LEFT_FRONT_DEG) * DEG_TO_RAD;
        float th1 = (rawAngleDeg - LEFT_FRONT_DEG) * DEG_TO_RAD;
        float c = COMP_GAIN * COMP_K * (cosf(th1) - cosf(th0));
        _leftWheelDelta  += c * LEFT_WHEEL_SIGN;
        _rightWheelDelta -= c * RIGHT_WHEEL_SIGN;

    } else if (leftBrake && !rightBrake) {
        // 3. LEFT BRAKE ONLY
        if (_inTurnZone && turnConfirmed) {
            _mode = MotionMode::TURN;
            _leftWheelDelta = 0.0f;
            _rightWheelDelta = TURN_STEP * RIGHT_WHEEL_SIGN;
        } else {
            _mode = MotionMode::CALM;
            _leftWheelDelta = 0.0f;
            _rightWheelDelta = 0.0f;
        }

    } else {
        // 4. RIGHT BRAKE ONLY
        if (_inTurnZone && turnConfirmed) {
            _mode = MotionMode::TURN;
            _leftWheelDelta = TURN_STEP * LEFT_WHEEL_SIGN;
            _rightWheelDelta = 0.0f;
        } else {
            _mode = MotionMode::CALM;
            _leftWheelDelta = 0.0f;
            _rightWheelDelta = 0.0f;
        }
    }
}

MotionSnapshot MotionController::getSnapshot() const {
    MotionSnapshot s;
    s.valDelta = _valDelta;
    s.leftWheelDelta = _leftWheelDelta;
    s.rightWheelDelta = _rightWheelDelta;
    s.mode = _mode;
    s.leftBrake = _leftBrake;
    s.rightBrake = _rightBrake;
    s.inTurnZone = _inTurnZone;
    return s;
}
