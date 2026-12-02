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

  const uint32_t beforeWrap = UINT32_MAX - 100;
  assert(drive.offer(beforeWrap));
  assert(drive.start(beforeWrap + 1, drive.version()));
  assert(!drive.expire(899));
  assert(drive.expire(900));
}
