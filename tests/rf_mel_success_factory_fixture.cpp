#include <rfmel/admin/AdminMEL.h>
#include <rfmel/admin/StatusControl.h>
#include <rfmel/admin/UCI_Control.h>
#include <rfmel/c2/C2MEL.h>
#include <rfmel/c2/ElementGroupCommand.h>
#include <rfmel/c2/JobDetail.h>
#include <rfmel/c2/JobRequest.h>
#include <rfmel/c2/VirtualAperture.h>
#include <rfmel/data/DataMEL.h>
#include <rfmel/factory/RFCreateFunctions.h>

#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

class TestStatusControl final : public ams::iface::rfmel::StatusControl {
public:
  explicit TestStatusControl(bool command_accepted = true,
                             bool command_throws = false)
      : command_accepted_(command_accepted), command_throws_(command_throws) {}

  ams::iface::mel::MFA_Status getStatus() const override {
    ams::iface::mel::MFA_Status status;
    status.setMFAState(state_);
    return status;
  }

  void setCallback(
      std::function<void(const ams::iface::mel::MFA_Status &)>) override {}

  ams::iface::mel::MFA_StatusDetailed getStatusDetailed() const override {
    return {};
  }

  void
  setCallback(std::function<void(const ams::iface::mel::MFA_StatusDetailed &)>)
      override {}

  ams::iface::rfmel::AntennaStatus getAntennaStatus() const override {
    return {};
  }

  void setCallback(
      std::function<void(const ams::iface::rfmel::AntennaStatus &)>) override {}

  ams::iface::mel::DiscreteStatus getDiscreteStatus() const override {
    return {};
  }

  void setCallback(
      std::function<void(const ams::iface::mel::DiscreteStatus &)>) override {}

  ams::iface::rfmel::SubsystemConfiguration
  getSubsystemConfiguration() const override {
    return {};
  }

  void setCallback(
      std::function<void(const ams::iface::rfmel::SubsystemConfiguration &)>)
      override {}

  ams::iface::mel::MFA_SecurityAuditRecord
  getSecurityAuditRecord() const override {
    return {};
  }

  void setCallback(
      std::function<void(const ams::iface::mel::MFA_SecurityAuditRecord &)>)
      override {}

  bool commandState(ams::iface::mel::MFA_State state) override {
    if (command_throws_) {
      throw std::runtime_error("commandState transport failed");
    }
    if (!command_accepted_) {
      return false;
    }
    state_ = state;
    return true;
  }

  bool commandErase() override { return false; }

private:
  bool command_accepted_ = true;
  bool command_throws_ = false;
  ams::iface::mel::MFA_State state_ =
      ams::iface::mel::MFA_State::Initialization;
};

class TestUciControl final : public ams::iface::rfmel::UCI_Control {
public:
  explicit TestUciControl(
      std::shared_ptr<ams::iface::rfmel::StatusControl> status_control =
          std::make_shared<TestStatusControl>())
      : status_control_(std::move(status_control)) {}

  std::shared_ptr<ams::iface::rfmel::StatusControl>
  getStatusControl() override {
    return status_control_;
  }

  std::shared_ptr<ams::iface::rfmel::BIT_Control> getBITControl() override {
    return nullptr;
  }

  std::shared_ptr<ams::iface::rfmel::CalibrationControl>
  getCalibrationControl() override {
    return nullptr;
  }

  std::shared_ptr<ams::iface::rfmel::SettingsControl>
  getSettingsControl() override {
    return nullptr;
  }

  std::shared_ptr<ams::iface::rfmel::PNT_Control> getPNTControl() override {
    return nullptr;
  }

  std::shared_ptr<ams::iface::rfmel::EMCON_Control> getEMCONControl() override {
    return nullptr;
  }

private:
  std::shared_ptr<ams::iface::rfmel::StatusControl> status_control_;
};

class TestAdminMel final : public ams::iface::rfmel::AdminMEL {
public:
  explicit TestAdminMel(std::string config,
                        std::shared_ptr<ams::iface::rfmel::UCI_Control>
                            uci_control = std::make_shared<TestUciControl>())
      : config_(std::move(config)), uci_control_(std::move(uci_control)) {}

  ams::iface::mel::VersionInfo getVersionInfo() const override {
    return ams::iface::mel::VersionInfo{1U, 1U, "test-admin", config_};
  }

  void shutdown() override {}

  std::shared_ptr<ams::iface::rfmel::UCI_Control> getUCIControl() override {
    return uci_control_;
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::SubsystemConfiguration>
  requestSubsystemConfiguration() override {
    std::promise<ams::iface::mel::ErrorOr<
        std::shared_ptr<ams::iface::rfmel::SubsystemConfiguration>>>
        promise;
    promise.set_value(
        ams::iface::mel::ErrorOr<
            std::shared_ptr<ams::iface::rfmel::SubsystemConfiguration>>(
            std::make_shared<ams::iface::rfmel::SubsystemConfiguration>()));
    return promise.get_future();
  }

private:
  std::string config_;
  std::shared_ptr<ams::iface::rfmel::UCI_Control> uci_control_;
};

class TestDataMel final : public ams::iface::rfmel::DataMEL {
public:
  explicit TestDataMel(std::string config) : config_(std::move(config)) {}

  ams::iface::mel::VersionInfo getVersionInfo() const override {
    return ams::iface::mel::VersionInfo{1U, 1U, "test-data", config_};
  }

  void shutdown() override {}

  ams::iface::mel::RequestFor<ams::iface::rfmel::ProductRxEndpoint>
  createProductRxEndpoint(ams::iface::rfmel::JobDataFormat, std::size_t,
                          char *) override {
    throw std::logic_error("test DataMEL endpoint method was not expected");
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::ExternalEndpoint>
  registerExternalRxEndpoint(
      ams::iface::rfmel::JobDataFormat,
      const ams::iface::rfmel::RDMAExternalEndpointParams &) override {
    throw std::logic_error(
        "test DataMEL external endpoint method was not expected");
  }

  const ams::iface::rfmel::RFMFAInfo &getRFMFAInfo() const override {
    throw std::logic_error("test DataMEL MFA info method was not expected");
  }

private:
  std::string config_;
};

class TestElementGroupCommand final
    : public ams::iface::rfmel::ElementGroupCommand {
public:
  explicit TestElementGroupCommand(std::string label,
                                   ams::iface::rfmel::Mode mode)
      : label_(std::move(label)), mode_(mode) {}

  std::string getElementGroupLabel() const override { return label_; }
  ams::iface::rfmel::Mode getMode() const override { return mode_; }
  void setMode(ams::iface::rfmel::Mode) {}
  ams::iface::rfmel::DataPipeConnections getEndpointIDs() const override {
    return pipes_;
  }

  std::vector<ams::iface::rfmel::FrequencyRange>
  getExpectedCenterFrequencies() const override {
    return {};
  }
  std::vector<ams::iface::rfmel::FrequencyRange> &
  getRefExpectedCenterFrequencies() override {
    return freqs_;
  }
  ams::iface::rfmel::TxPowerLevel getTxPower() const override { return 0.0; }
  ams::iface::rfmel::DutyFactor getDesiredDutyFactor() const override {
    return 0.0;
  }
  ams::iface::rfmel::DataPipeConnections &getRefEndpointIDs() override {
    return pipes_;
  }
  void
  addExpectedCenterFrequencies(ams::iface::rfmel::FrequencyRange) override {}
  void setTxPower(ams::iface::rfmel::TxPowerLevel) override {}
  void setDesiredDutyFactor(ams::iface::rfmel::DutyFactor) override {}
  void addEndpointIDs(const std::set<ams::iface::rfmel::EndpointID> &,
                      ams::iface::rfmel::DataPipeLabel) override {}
  std::vector<ams::iface::rfmel::PointingType>
  getExpectedPointingAngles() override {
    return {};
  }
  void
  addExpectedPointingAngle(ams::iface::rfmel::PointingType const &) override {}
  std::vector<ams::iface::rfmel::PointingType> &
  getRefExpectedPointingAngles() override {
    return points_;
  }

private:
  std::string label_;
  ams::iface::rfmel::Mode mode_;
  std::vector<ams::iface::rfmel::EndpointID> endpoint_ids_;
  std::vector<ams::iface::rfmel::FrequencyRange> freqs_;
  ams::iface::rfmel::DataPipeConnections pipes_;
  std::vector<ams::iface::rfmel::PointingType> points_;
};

class TestJobDetail final : public ams::iface::rfmel::JobDetail {
public:
  void addJobIntervals(
      const std::vector<ams::iface::rfmel::JobInterval> &) override {}
  std::future<ams::iface::rfmel::JobStatus> finalize() override {
    std::promise<ams::iface::rfmel::JobStatus> promise;
    promise.set_value(ams::iface::rfmel::JobStatus());
    return promise.get_future();
  }

  ams::util::math::UTCTime actualStartTime() const override { return {}; }
  const std::function<void(ams::iface::rfmel::JobIntervalStatus)> &
  getJobIntervalStatusCallback() const override {
    return cb_;
  }
  ams::util::math::Femtoseconds totalJobDuration() const override {
    return ams::util::math::Femtoseconds(0);
  }
  ams::iface::rfmel::VirtualApertureInstanceID
  getVAInstanceID() const override {
    return 0;
  }
  ams::iface::rfmel::VirtualApertureDefinitionID
  getVADefinitionID() const override {
    return 0;
  }
  uint32_t getJobDetailsID() const override { return 0; }
  void flush() override {}
  void registerJobIntervalStatusCallback(
      const std::function<void(ams::iface::rfmel::JobIntervalStatus)> &)
      override {}
  void cancelRemainingJobIntervals() override {}
  ams::iface::rfmel::CancelStatus cancelJob() override {
    return ams::iface::rfmel::CancelStatus{};
  }
  void extendJobEvent(uint32_t, ams::iface::rfmel::JobEventID,
                      ams::util::math::Femtoseconds) override {}
  std::vector<ams::iface::rfmel::StreamID>
  getRxStreamIDs(size_t = 0) const override {
    return {};
  }
  uint32_t getJobRequestId() const override { return 0; }
  ams::util::math::Femtoseconds getLookAheadTime() const override {
    return ams::util::math::Femtoseconds(0);
  }

private:
  std::function<void(ams::iface::rfmel::JobIntervalStatus)> cb_;
};

class TestVirtualAperture final : public ams::iface::rfmel::VirtualAperture {
public:
  explicit TestVirtualAperture(bool reject_job = false)
      : reject_job_(reject_job) {}

  std::vector<std::string> getElementGroupLabels() const override {
    return {"test_rx_group", "test_tx_group"};
  }

  std::shared_ptr<ams::iface::rfmel::ElementGroupCommand>
  createElementGroupCommand(
      std::shared_ptr<ams::iface::rfmel::ElementGroupDescriptor>) override {
    return nullptr;
  }
  std::shared_ptr<ams::iface::rfmel::ElementGroupCommand>
  createElementGroupCommand(
      ams::iface::rfmel::ElementGroupLabel label) override {
    if (label == "test_rx_group") {
      return std::make_shared<TestElementGroupCommand>(
          label, ams::iface::rfmel::Mode::RX);
    }
    return std::make_shared<TestElementGroupCommand>(
        label, ams::iface::rfmel::Mode::TX);
  }
  ams::iface::mel::RequestFor<ams::iface::rfmel::JobDetail>
  requestJob(ams::iface::rfmel::JobRequest &) override {
    std::promise<
        ams::iface::mel::ErrorOr<std::shared_ptr<ams::iface::rfmel::JobDetail>>>
        promise;
    if (reject_job_) {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::JobDetail>>(
          ams::iface::mel::Error(ams::iface::mel::ErrorCode::Unsupported,
                                 "test rejection")));
    } else {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::JobDetail>>(
          std::make_shared<TestJobDetail>()));
    }
    return promise.get_future();
  }

  ams::iface::rfmel::VirtualApertureDefinitionID getID() const override {
    return 0;
  }
  size_t addStatusCallback(
      const std::function<void(ams::iface::rfmel::BaseVirtualAperture &)> &)
      override {
    return 0;
  }
  void removeStatusCallback(size_t) override {}
  ams::iface::rfmel::VirtualApertureStatus getStatus() const override {
    return ams::iface::rfmel::VirtualApertureStatus::None;
  }
  ams::iface::rfmel::VirtualApertureStatus getInstanceStatus(
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return ams::iface::rfmel::VirtualApertureStatus::None;
  }
  std::vector<ams::iface::rfmel::VirtualApertureInstanceID>
  getAllInstances() const override {
    return {};
  }
  std::vector<ams::iface::rfmel::VirtualApertureInstanceID>
  getInstances(ams::iface::rfmel::FaceID) const override {
    return {};
  }
  ams::iface::rfmel::VirtualApertureInstanceStatusReport
  getInstanceStatusReport(
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return {};
  }
  std::set<ams::iface::rfmel::VirtualApertureInstanceID>
  getVAInstanceIDs() const override {
    return {};
  }
  ams::iface::rfmel::ElementGroupDescriptorLookupMap
  getElementGroups() const override {
    return {};
  }
  ams::iface::rfmel::ElementGroupConnections getDataPipes() override {
    return {};
  }
  bool isCachedWaveformSupported() const override { return false; }
  std::shared_ptr<ams::iface::rfmel::Weights>
  getStaticWeights(const std::string &) const override {
    return nullptr;
  }
  bool dynamicWeightsSupported() const override { return false; }
  std::shared_ptr<ams::iface::rfmel::Weights>
  createWeights(const std::string &, ams::iface::rfmel::WeightType) override {
    return nullptr;
  }
  bool isSingleGroup() const override { return true; }
  double getTxRadiatedPower(
      size_t, ams::iface::rfmel::TxPowerModeID, double,
      ams::iface::rfmel::WeightType, double, ams::iface::rfmel::AnglePair,
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return 0.0;
  }
  double getTxPeakRadiatedPower(
      size_t, ams::iface::rfmel::TxPowerModeID, double, double,
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return 0.0;
  }
  double getTxApertureGain(
      size_t, ams::iface::rfmel::TxPowerModeID, ams::iface::rfmel::WeightType,
      double, ams::iface::rfmel::AnglePair,
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return 0.0;
  }
  double getMaxTxAttenuation(
      size_t, ams::iface::rfmel::TxPowerModeID,
      ams::iface::rfmel::VirtualApertureInstanceID) const override {
    return 0.0;
  }
  std::map<ams::iface::rfmel::LocalFunctionTypeID, size_t>
  getLocalFunctions() const override {
    return {};
  }
  std::vector<ams::iface::rfmel::VirtualApertureStatus> getLocalFunctionStatus(
      ams::iface::rfmel::VirtualApertureInstanceID,
      ams::iface::rfmel::LocalFunctionTypeID) const override {
    return {};
  }

private:
  bool reject_job_;
};

class TestC2Mel final : public ams::iface::rfmel::C2MEL {
public:
  explicit TestC2Mel(std::string config) : config_(std::move(config)) {}

  ams::iface::mel::VersionInfo getVersionInfo() const override {
    return ams::iface::mel::VersionInfo{1U, 1U, "test-c2", config_};
  }

  void shutdown() override {}

  ams::iface::mel::RequestFor<ams::iface::rfmel::VirtualAperture>
  requestVirtualAperture(
      ams::iface::rfmel::VirtualApertureDefinitionID,
      ams::iface::rfmel::Priority, const std::vector<std::string> &,
      const std::string &,
      const std::vector<ams::iface::mel::UCI_ID> &) override {
    std::promise<ams::iface::mel::ErrorOr<
        std::shared_ptr<ams::iface::rfmel::VirtualAperture>>>
        promise;
    if (config_ == "reject-va") {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::VirtualAperture>>(
          ams::iface::mel::Error(ams::iface::mel::ErrorCode::Unsupported,
                                 "test rejection")));
    } else if (config_ == "reject-job") {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::VirtualAperture>>(
          std::make_shared<TestVirtualAperture>(true)));
    } else {
      promise.set_value(ams::iface::mel::ErrorOr<
                        std::shared_ptr<ams::iface::rfmel::VirtualAperture>>(
          std::make_shared<TestVirtualAperture>(false)));
    }
    return promise.get_future();
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::CachedWaveform>
  requestCachedWaveform(ams::iface::rfmel::Priority,
                        const std::vector<std::complex<double>> &,
                        ams::iface::rfmel::Frequency) override {
    throw std::logic_error("TestC2Mel::requestCachedWaveform unexpected");
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::WaveformTxEndpoint>
  createWaveformTxEndpoint(ams::iface::rfmel::JobDataFormat, std::size_t,
                           char *) override {
    throw std::logic_error("TestC2Mel::createWaveformTxEndpoint unexpected");
  }

  ams::iface::mel::RequestFor<ams::iface::rfmel::ExternalEndpoint>
  registerExternalTxEndpoint(
      ams::iface::rfmel::JobDataFormat,
      const ams::iface::rfmel::RDMAExternalEndpointParams &) override {
    throw std::logic_error("TestC2Mel::registerExternalTxEndpoint unexpected");
  }

  const ams::iface::rfmel::RFMFAInfo &getRFMFAInfo() const override {
    throw std::logic_error("TestC2Mel::getRFMFAInfo unexpected");
  }

private:
  std::string config_;
};

} // namespace

extern "C" std::shared_ptr<ams::iface::rfmel::AdminMEL>
createAdminMEL(std::string_view config) {
  if (config == "null-uci-control") {
    return std::make_shared<TestAdminMel>(std::string{config}, nullptr);
  }
  if (config == "null-status-control") {
    return std::make_shared<TestAdminMel>(
        std::string{config}, std::make_shared<TestUciControl>(nullptr));
  }
  if (config == "reject-command") {
    return std::make_shared<TestAdminMel>(
        std::string{config}, std::make_shared<TestUciControl>(
                                 std::make_shared<TestStatusControl>(false)));
  }
  if (config == "throw-command") {
    return std::make_shared<TestAdminMel>(
        std::string{config},
        std::make_shared<TestUciControl>(
            std::make_shared<TestStatusControl>(true, true)));
  }
  return std::make_shared<TestAdminMel>(std::string{config});
}

extern "C" std::shared_ptr<ams::iface::rfmel::DataMEL>
createDataMEL(std::string_view config) {
  return std::make_shared<TestDataMel>(std::string{config});
}

extern "C" std::shared_ptr<ams::iface::rfmel::C2MEL>
createC2MEL(std::string_view config) {
  return std::make_shared<TestC2Mel>(std::string{config});
}
