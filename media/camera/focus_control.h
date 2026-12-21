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

// Autofocus on top of the V4L2_CID_AUTO_FOCUS_* controls of a sensor that
// runs the focus search itself (single-shot AF only, like the ISX012).

#ifndef V4L2_CAMERA_HAL_FOCUS_CONTROL_H_
#define V4L2_CAMERA_HAL_FOCUS_CONTROL_H_

#include <memory>
#include <mutex>
#include <vector>

#include "metadata/partial_metadata_interface.h"
#include "v4l2_wrapper.h"

namespace v4l2_camera_hal {

// Owns ANDROID_CONTROL_AF_MODE, AF_TRIGGER, AF_STATE and ANDROID_LENS_STATE.
// These are one component, not a Control and a State each, because a request
// can change the mode and trigger a search at once, and the components of a
// Metadata are applied in no particular order.
class FocusControl : public PartialMetadataInterface {
 public:
  // Whether |device| has the controls this needs. |device| must be connected.
  static bool IsSupported(const std::shared_ptr<V4L2Wrapper>& device);

  explicit FocusControl(std::shared_ptr<V4L2Wrapper> device);

  virtual std::vector<int32_t> StaticTags() const override;
  virtual std::vector<int32_t> ControlTags() const override;
  virtual std::vector<int32_t> DynamicTags() const override;

  virtual int PopulateStaticFields(
      android::CameraMetadata* metadata) const override;
  virtual int PopulateDynamicFields(
      android::CameraMetadata* metadata) const override;
  virtual int PopulateTemplateRequest(
      int template_type, android::CameraMetadata* metadata) const override;
  virtual bool SupportsRequestValues(
      const android::CameraMetadata& metadata) const override;
  virtual int SetRequestValues(
      const android::CameraMetadata& metadata) override;

 private:
  // All of these require |lock_|.
  // Forget the state of the previous connection to the device, where the
  // sensor was powered down in between.
  void CheckSession() const;
  void SetMode(uint8_t mode);
  void SetTrigger(uint8_t trigger);
  // Follow a running search.
  void UpdateState() const;

  const std::shared_ptr<V4L2Wrapper> device_;
  mutable std::mutex lock_;
  mutable uint32_t session_;
  uint8_t mode_;
  mutable uint8_t trigger_;
  mutable uint8_t state_;
};

}  // namespace v4l2_camera_hal

#endif  // V4L2_CAMERA_HAL_FOCUS_CONTROL_H_
