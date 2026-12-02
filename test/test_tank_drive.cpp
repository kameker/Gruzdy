#include <cassert>
#include "tank_drive.h"

int main() {
  WheelDirections wheels{};
  assert(parseDriveDirection("forward", wheels) && wheels.left == 1 && wheels.right == 1);
  assert(parseDriveDirection("backward", wheels) && wheels.left == -1 && wheels.right == -1);
  assert(parseDriveDirection("left", wheels) && wheels.left == -1 && wheels.right == 1);
  assert(parseDriveDirection("right", wheels) && wheels.left == 1 && wheels.right == -1);
  assert(!parseDriveDirection("", wheels) && !parseDriveDirection("forward ", wheels));
  uint8_t power = 0;
  assert(parseDrivePower("1", power) && power == 1);
  assert(parseDrivePower("100", power) && power == 100);
  assert(!parseDrivePower("0", power) && !parseDrivePower("101", power));
  assert(!parseDrivePower("50.5", power) && !parseDrivePower("+50", power));

  int8_t axis = 0;
  assert(parseDriveAxis("-100", axis) && axis == -100);
  assert(parseDriveAxis("0", axis) && axis == 0);
  assert(parseDriveAxis("100", axis) && axis == 100);
  assert(!parseDriveAxis("", axis) && !parseDriveAxis("-", axis));
  assert(!parseDriveAxis("-101", axis) && !parseDriveAxis("101", axis));
  assert(!parseDriveAxis("+25", axis) && !parseDriveAxis("20.5", axis));
  const auto left = mixDriveAxes(-100, 0);
  assert(left.left == -100 && left.right == 100);
  const auto forward = mixDriveAxes(0, 40);
  assert(forward.left == 40 && forward.right == 40);
  const auto reverse = mixDriveAxes(0, -40);
  assert(reverse.left == -40 && reverse.right == -40);
  const auto curve = mixDriveAxes(30, 60);
  assert(curve.left == 90 && curve.right == 30);
  const auto fullCurve = mixDriveAxes(70, 70);
  assert(fullCurve.left == 100 && fullCurve.right == 0);
  const auto limitedCurve = mixDriveAxes(70, 70, 60);
  assert(limitedCurve.left == 60 && limitedCurve.right == 0);
  const auto center = mixDriveAxes(0, 0);
  assert(center.left == 0 && center.right == 0);

  DriveLease drive(123);
  assert(!drive.start(100, 0) && !drive.renew(100, 0));
  assert(drive.offer(100));
  const uint32_t first = drive.version();
  assert(drive.offer(200));
  assert(!drive.start(201, first));
  assert(!drive.start(1200, drive.version()));  // Delayed initial command.
  const uint32_t expiredOffer = drive.version();
  assert(drive.expire(1200));
  assert(!drive.start(200, expiredOffer));  // Even after the clock wraps to the time of the offer.
  assert(drive.offer(1200));
  const uint32_t start = drive.version();
  assert(drive.start(1201, start));
  assert(!drive.offer(1202) && !drive.renew(1203, start));
  assert(!drive.stop(first));  // A release from a previous press cannot stop this one.
  assert(drive.renew(1450, drive.version()));
  assert(!drive.expire(2449));
  const uint32_t lateRenewal = drive.version();
  assert(!drive.renew(2450, lateRenewal));
  assert(drive.expire(2450) && !drive.expire(2451));
  assert(!drive.start(2452, lateRenewal));
  assert(drive.offer(2453));
  const uint32_t cancelled = drive.version();
  assert(drive.stop(cancelled));
  assert(!drive.start(2454, cancelled));
  assert(!drive.steer(2454, cancelled));

  assert(drive.offer(2455));
  const uint32_t joystick = drive.version();
  assert(drive.steer(2456, joystick));
  assert(!drive.steer(2457, joystick));
  assert(drive.steer(2458, drive.version()));
  assert(drive.stop(joystick));
  assert(!drive.steer(2459, drive.version()));

  const uint32_t beforeWrap = UINT32_MAX - 100;
  assert(drive.offer(beforeWrap));
  assert(drive.start(beforeWrap + 1, drive.version()));
  assert(!drive.expire(899));
  assert(drive.expire(900));
}
