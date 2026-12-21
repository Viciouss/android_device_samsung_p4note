/*
 * Copyright 2016 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

//#define LOG_NDEBUG 0
#define LOG_TAG "FocusControl"

#include "focus_control.h"

#include <algorithm>

#include <linux/videodev2.h>
#include <system/camera_metadata.h>

#include "common.h"
#include "metadata/metadata_common.h"

namespace v4l2_camera_hal {

namespace {

// OFF means manual focus, which there is no control for: the lens rests at
// the far end of the normal range, close enough to infinity.
const std::vector<uint8_t> kModes = {ANDROID_CONTROL_AF_MODE_OFF,
                                     ANDROID_CONTROL_AF_MODE_AUTO,
                                     ANDROID_CONTROL_AF_MODE_MACRO};

bool IsMode(uint8_t mode) {
  return std::find(kModes.begin(), kModes.end(), mode) != kModes.end();
}

}  // namespace

bool FocusControl::IsSupported(const std::shared_ptr<V4L2Wrapper>& device) {
  return device->HasFocusControl(V4L2_CID_AUTO_FOCUS_START) &&
         device->HasFocusControl(V4L2_CID_AUTO_FOCUS_STOP) &&
         device->HasFocusControl(V4L2_CID_AUTO_FOCUS_STATUS) &&
         device->HasFocusControl(V4L2_CID_AUTO_FOCUS_RANGE);
}

FocusControl::FocusControl(std::shared_ptr<V4L2Wrapper> device)
    : device_(std::move(device)),
      session_(device_->focus_session()),
      mode_(ANDROID_CONTROL_AF_MODE_AUTO),
      trigger_(ANDROID_CONTROL_AF_TRIGGER_IDLE),
      state_(ANDROID_CONTROL_AF_STATE_INACTIVE) {}

std::vector<int32_t> FocusControl::StaticTags() const {
  return {ANDROID_CONTROL_AF_AVAILABLE_MODES};
}

std::vector<int32_t> FocusControl::ControlTags() const {
  return {ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_TRIGGER};
}

std::vector<int32_t> FocusControl::DynamicTags() const {
  return {ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_TRIGGER,
          ANDROID_CONTROL_AF_STATE, ANDROID_LENS_STATE};
}

int FocusControl::PopulateStaticFields(
    android::CameraMetadata* metadata) const {
  return UpdateMetadata(metadata, ANDROID_CONTROL_AF_AVAILABLE_MODES, kModes);
}

int FocusControl::PopulateDynamicFields(
    android::CameraMetadata* metadata) const {
  std::lock_guard<std::mutex> lock(lock_);
  CheckSession();
  UpdateState();

  int res = UpdateMetadata(metadata, ANDROID_CONTROL_AF_MODE, mode_);
  if (res) {
    return res;
  }
  res = UpdateMetadata(metadata, ANDROID_CONTROL_AF_TRIGGER, trigger_);
  if (res) {
    return res;
  }
  res = UpdateMetadata(metadata, ANDROID_CONTROL_AF_STATE, state_);
  if (res) {
    return res;
  }
  const uint8_t lens_state = state_ == ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN
                                 ? ANDROID_LENS_STATE_MOVING
                                 : ANDROID_LENS_STATE_STATIONARY;
  return UpdateMetadata(metadata, ANDROID_LENS_STATE, lens_state);
}

int FocusControl::PopulateTemplateRequest(
    int /*template_type*/, android::CameraMetadata* metadata) const {
  const uint8_t mode = ANDROID_CONTROL_AF_MODE_AUTO;
  int res = UpdateMetadata(metadata, ANDROID_CONTROL_AF_MODE, mode);
  if (res) {
    return res;
  }
  const uint8_t trigger = ANDROID_CONTROL_AF_TRIGGER_IDLE;
  return UpdateMetadata(metadata, ANDROID_CONTROL_AF_TRIGGER, trigger);
}

bool FocusControl::SupportsRequestValues(
    const android::CameraMetadata& metadata) const {
  if (metadata.isEmpty()) {
    return true;
  }

  uint8_t value;
  if (metadata.exists(ANDROID_CONTROL_AF_MODE) &&
      (SingleTagValue(metadata, ANDROID_CONTROL_AF_MODE, &value) ||
       !IsMode(value))) {
    HAL_LOGE("Unsupported AF mode requested.");
    return false;
  }
  if (metadata.exists(ANDROID_CONTROL_AF_TRIGGER) &&
      (SingleTagValue(metadata, ANDROID_CONTROL_AF_TRIGGER, &value) ||
       (value != ANDROID_CONTROL_AF_TRIGGER_IDLE &&
        value != ANDROID_CONTROL_AF_TRIGGER_START &&
        value != ANDROID_CONTROL_AF_TRIGGER_CANCEL))) {
    HAL_LOGE("Unsupported AF trigger requested.");
    return false;
  }
  return true;
}

int FocusControl::SetRequestValues(const android::CameraMetadata& metadata) {
  if (metadata.isEmpty()) {
    return 0;
  }

  std::lock_guard<std::mutex> lock(lock_);
  CheckSession();

  // Focusing is best effort: none of this fails the request.
  uint8_t value;
  if (metadata.exists(ANDROID_CONTROL_AF_MODE) &&
      SingleTagValue(metadata, ANDROID_CONTROL_AF_MODE, &value) == 0 &&
      IsMode(value)) {
    SetMode(value);
  }
  // A request without a trigger doesn't trigger anything.
  if (!metadata.exists(ANDROID_CONTROL_AF_TRIGGER) ||
      SingleTagValue(metadata, ANDROID_CONTROL_AF_TRIGGER, &value) != 0) {
    value = ANDROID_CONTROL_AF_TRIGGER_IDLE;
  }
  SetTrigger(value);
  return 0;
}

void FocusControl::CheckSession() const {
  const uint32_t session = device_->focus_session();
  if (session != session_) {
    session_ = session;
    trigger_ = ANDROID_CONTROL_AF_TRIGGER_IDLE;
    state_ = ANDROID_CONTROL_AF_STATE_INACTIVE;
  }
}

void FocusControl::SetMode(uint8_t mode) {
  if (mode == mode_) {
    return;
  }

  // Changing the range aborts a search and puts the lens at the start of the
  // new range. The sensor keeps the range over a power cycle.
  const int32_t range = mode == ANDROID_CONTROL_AF_MODE_MACRO
                            ? V4L2_AUTO_FOCUS_RANGE_MACRO
                            : V4L2_AUTO_FOCUS_RANGE_NORMAL;
  int res = device_->SetFocusControl(V4L2_CID_AUTO_FOCUS_RANGE, range);
  if (res) {
    HAL_LOGE("Failed to set the focus range for AF mode %d: %d", mode, res);
    return;
  }
  mode_ = mode;
  state_ = ANDROID_CONTROL_AF_STATE_INACTIVE;
}

void FocusControl::SetTrigger(uint8_t trigger) {
  // A repeating request that still carries a trigger starts one search, not
  // one after the other.
  const bool repeated = trigger == trigger_;
  trigger_ = trigger;
  if (mode_ == ANDROID_CONTROL_AF_MODE_OFF) {
    return;
  }

  if (trigger == ANDROID_CONTROL_AF_TRIGGER_START && !repeated) {
    int res = device_->SetFocusControl(V4L2_CID_AUTO_FOCUS_START, 0);
    if (res) {
      // E.g. EBUSY in the first request, before the stream is on.
      HAL_LOGE("Failed to start autofocus: %d", res);
      state_ = ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
      return;
    }
    state_ = ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN;
  } else if (trigger == ANDROID_CONTROL_AF_TRIGGER_CANCEL &&
             state_ != ANDROID_CONTROL_AF_STATE_INACTIVE) {
    int res = device_->SetFocusControl(V4L2_CID_AUTO_FOCUS_STOP, 0);
    if (res) {
      HAL_LOGE("Failed to stop autofocus: %d", res);
    }
    state_ = ANDROID_CONTROL_AF_STATE_INACTIVE;
  }
}

void FocusControl::UpdateState() const {
  if (state_ != ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN) {
    return;
  }

  int32_t status = 0;
  int res = device_->GetFocusControl(V4L2_CID_AUTO_FOCUS_STATUS, &status);
  if (res) {
    HAL_LOGE("Failed to read the autofocus status: %d", res);
    state_ = ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
  } else if (status & V4L2_AUTO_FOCUS_STATUS_BUSY) {
    // Still searching.
  } else if (status & V4L2_AUTO_FOCUS_STATUS_REACHED) {
    state_ = ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED;
  } else {
    // Failed, or idle again because the stream was restarted meanwhile.
    state_ = ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
  }
}

}  // namespace v4l2_camera_hal
