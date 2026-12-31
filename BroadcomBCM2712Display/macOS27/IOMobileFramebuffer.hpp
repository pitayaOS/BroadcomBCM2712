//
//  IOMobileFramebuffer.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Declarations of interfaces of Apple's. Our own text here is under the Apache License 2.0; CREDITS.md says where each declaration comes from.
//
//  The classes of IOMobileGraphicsFamily in macOS 27.3.1 (26C91), for which Apple publishes no headers. Made by Tools/Display/apple-classes.py
//  from the KDK; do not edit. The order of the methods is the order in Apple's vtables. Return types are not in the binaries:
//  uint64_t stands for all that we do not know, so look at the method before you use more of a result than its low bits.
//

#ifndef IOMobileFramebuffer_hpp
#define IOMobileFramebuffer_hpp

#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winconsistent-missing-override"
#pragma clang diagnostic ignored "-Wsuggest-override"
#pragma clang diagnostic ignored "-Woverloaded-virtual"

class IOSurface; class IOMobileFramebufferUserClient;
namespace IOMFB { struct RefreshTimingAttributes; namespace AP { struct DisplayedData; } }
enum DisplayColorRemapMode : int;
enum IOMFBColorMatrixFunction : int;
enum IOMFBCoreAnalyticsDataType : int;
enum IOMFBParameterName : int;
enum IOMFBSwapCompletionState : int;
enum IOMFBSwapRequestIntent : int;
enum IOMFB_AOT_1Hz_Feature_Flags : int;
enum IOMFB_NotificationType : int;
enum IOMFB_VSH_Forced_Event_Type : int;
enum IOMFB_VSH_Phase_Type : int;
enum iomfb_power_trace_event_t : int;
struct DisplayArea;
struct IOMFBBigBlock;
struct IOMFBColorFixedMatrix;
struct IOMFBGammaTable;
struct IOMFBKernelTestsArguments;
struct IOMFBMirroringCapability;
struct IOMFBNotifyRequest;
struct IOMFBNotifyRequestArgs;
struct IOMFBOverscanSafeRect;
struct IOMFBSwapIORequest;
struct IOMFBSwapIORequestHeadName;
struct IOMFBSwapInfo;
struct IOMFBSwapRec;
struct IOMFB_TiledDisplayInfo;
struct SwapInfoBlob;
struct UpstreamHeader;
struct _IOMFBKernGainMap;
struct _IOMFBKernGainMapCapBuffer;
struct _IOMFBKernLPRMetadata;
struct __VideoDestEdgeAlpha;

class IOMobileFramebuffer : public IOService
{
    OSDeclareAbstractStructors(IOMobileFramebuffer)

public:
    virtual uint64_t has_multiple_dcp(bool*, bool*);
    virtual uint64_t get_dcp_rolename(char*, unsigned int);
    virtual uint64_t supports_write_debug_info();
    virtual uint64_t swapping_client_did_start(IOMobileFramebufferUserClient*) = 0;
    virtual uint64_t swapping_client_will_stop(IOMobileFramebufferUserClient*) = 0;
    virtual uint64_t first_client_open() = 0;
    virtual uint64_t last_client_close();
    virtual uint64_t rotate_surface(unsigned int, unsigned int, unsigned int) = 0;
    virtual uint64_t default_fb_surface(unsigned int, unsigned int) = 0;
    virtual uint64_t get_framebuffer_id() = 0;
    virtual uint64_t swap_wait(IOMobileFramebufferUserClient*, unsigned int, unsigned int, unsigned int) = 0;
    virtual uint64_t swap_start(unsigned int*, IOUserClient*) = 0;
    virtual uint64_t swap_submit(IOMFBSwapRec*, IOUserClient*, unsigned int*) = 0;
    virtual uint64_t swap_signal(unsigned int, unsigned int) = 0;
    virtual uint64_t set_debug_flags(unsigned int, unsigned int, unsigned int*) = 0;
    virtual uint64_t set_flags(unsigned int, unsigned int, unsigned int*) = 0;
    virtual uint64_t wait_for_start_complete() = 0;
    virtual uint64_t set_display_device(unsigned int) = 0;
    virtual uint64_t is_main_display() const = 0;
    virtual uint64_t set_digital_out_mode(unsigned int, unsigned int) = 0;
    virtual uint64_t get_digital_out_state(unsigned int*) = 0;
    virtual uint64_t set_canvas_size(unsigned int, unsigned int) = 0;
    virtual uint64_t get_dot_pitch(unsigned int*) = 0;
    virtual uint64_t get_dot_pitch_float(float*);
    virtual uint64_t get_display_area(DisplayArea*) = 0;
    virtual uint64_t get_HDCP_downstream_state(UpstreamHeader*) = 0;
    virtual uint64_t hdcp_send_request(unsigned char const*, unsigned long, IOMFBNotifyRequestArgs*) = 0;
    virtual uint64_t hdcp_get_reply(IOMemoryMap*, unsigned long*) = 0;
    virtual uint64_t hdcp_client_will_stop(IOMobileFramebufferUserClient*) = 0;
    virtual uint64_t get_protection_options(unsigned long long*) = 0;
    virtual uint64_t set_tvout_mode(unsigned int) = 0;
    virtual uint64_t set_tvout_signaltype(unsigned int) = 0;
    virtual uint64_t set_wss_info(unsigned int, unsigned int) = 0;
    virtual uint64_t set_content_flags(unsigned int) = 0;
    virtual uint64_t get_gamma_table(IOMFBGammaTable*) = 0;
    virtual uint64_t set_gamma_table(IOMFBGammaTable*) = 0;
    virtual uint64_t get_matrix(unsigned int, unsigned long long (*) [3][3]) const = 0;
    virtual uint64_t set_matrix(unsigned int, unsigned long long const (*) [3][3]) = 0;
    virtual uint64_t set_contrast(float*) = 0;
    virtual uint64_t set_white_on_black_mode(unsigned int) = 0;
    virtual uint64_t set_color_remap_mode(DisplayColorRemapMode) = 0;
    virtual uint64_t get_color_remap_mode(DisplayColorRemapMode*) const = 0;
    virtual uint64_t setBrightnessCorrection(unsigned int) = 0;
    virtual uint64_t add_notification(IOMFB_NotificationType, IOMFBNotifyRequest*, IOMFBNotifyRequestArgs*) = 0;
    virtual uint64_t remove_notification(IOMFB_NotificationType, IOMFBNotifyRequest*) = 0;
    virtual uint64_t set_notify_tag_mask(IOMFB_NotificationType, IOMFBNotifyRequest*, unsigned int) = 0;
    virtual uint64_t set_notify_tag_mask_gated(IOMFB_NotificationType, IOMFBNotifyRequest*, unsigned int) = 0;
    virtual uint64_t resend_notify_tag_mask_gated();
    virtual uint64_t supported_frame_info(unsigned int, unsigned int*, char (*) [64], unsigned int*) = 0;
    virtual uint64_t crc_notify(unsigned int, unsigned int, unsigned int) = 0;
    virtual uint64_t powerstate_notify(bool, bool) = 0;
    virtual uint64_t enable_stats(unsigned int) = 0;
    virtual uint64_t swap_cancel(unsigned int) = 0;
    virtual uint64_t swap_cancel_all(unsigned long long) = 0;
    virtual uint64_t swap_cancel_all_get_current(unsigned int*) = 0;
    virtual uint64_t swap_get_current(unsigned int*) = 0;
    virtual uint64_t surface_is_replaceable(unsigned int, bool*) = 0;
    virtual uint64_t kernel_tests(IOMFBKernelTestsArguments*) = 0;
    virtual uint64_t splc_set_brightness(unsigned int) = 0;
    virtual uint64_t splc_get_brightness(unsigned int*) = 0;
    virtual uint64_t set_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char const*, unsigned long) = 0;
    virtual uint64_t get_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char*, unsigned long) const = 0;
    virtual uint64_t abort_block(task_t, unsigned int) const = 0;
    virtual uint64_t get_buf_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char const*, unsigned long) = 0;
    virtual uint64_t start_task(task_t, unsigned int, IOMFBBigBlock*) = 0;
    virtual uint64_t abort_task(task_t, unsigned int) = 0;
    virtual uint64_t check_task_status(task_t, unsigned int, IOMFBBigBlock*) = 0;
    virtual uint64_t get_block_size(task_t, unsigned int, unsigned int*) = 0;
    virtual uint64_t create_gain_map(task_t, IOUserClient*, _IOMFBKernGainMap const*, unsigned int*);
    virtual uint64_t set_gain_map_cap_buffer(task_t, IOUserClient*, _IOMFBKernGainMapCapBuffer const*);
    virtual uint64_t create_lpr_metadata(task_t, IOUserClient*, _IOMFBKernLPRMetadata const*, unsigned int*);
    virtual uint64_t swap_set_color_matrix(IOMFBColorFixedMatrix*, IOMFBColorMatrixFunction, unsigned int) = 0;
    virtual uint64_t set_parameter(IOMFBParameterName, unsigned long long const*, unsigned int) = 0;
    virtual uint64_t setAPIPowerState(unsigned long, IOService*) = 0;
    virtual uint64_t printRegs() = 0;
    virtual uint64_t enable_disable_dithering(unsigned int) = 0;
    virtual uint64_t enable_disable_video_power_savings(unsigned int) = 0;
    virtual uint64_t set_video_dac_gain(unsigned int) = 0;
    virtual uint64_t set_line21_data(unsigned int) = 0;
    virtual uint64_t enableInternalToExternalMirroring(bool) = 0;
    virtual uint64_t getExternalMirroringCapability(IOMFBMirroringCapability*) = 0;
    virtual uint64_t setRenderingAngle(float*) = 0;
    virtual uint64_t setOverscanSafeRegion(IOMFBOverscanSafeRect*) = 0;
    virtual uint64_t set_underrun_color(unsigned int) = 0;
    virtual uint64_t announce_next_swap_pts(unsigned long long) = 0;
    virtual uint64_t get_current_absolute_time() const = 0;
    virtual uint64_t get_lpr_frame_timestamp();
    virtual uint64_t get_default_surface(task_t, unsigned int*) = 0;
    virtual uint64_t get_displayed_surface(task_t, unsigned int*, unsigned int) = 0;
    virtual uint64_t factory_portal(void*, task_t) = 0;
    virtual uint64_t executeFactoryConfigurations_gated() = 0;
    virtual uint64_t display_width() const = 0;
    virtual uint64_t display_height() const = 0;
    virtual uint64_t get_display_size(unsigned int*, unsigned int*) const = 0;
    virtual uint64_t get_link_quality() = 0;
    virtual uint64_t protection_bits();
    virtual uint64_t check_drm(IOSurface*);
    virtual uint64_t global_index() const;
    virtual uint64_t get_second_external_state();
    virtual uint64_t get_clamshell_state(bool);
    virtual uint64_t set_clamshell_state(unsigned int);
    virtual uint64_t get_ap_shared_disp_state();
    virtual uint64_t get_ap_soft_power_state();
    virtual uint64_t set_power_on_pending();
    virtual uint64_t is_power_on_pending();
    virtual uint64_t ap_power_debug_trace(iomfb_power_trace_event_t, unsigned int, unsigned int, unsigned int, unsigned int);
    virtual uint64_t get_ap_power_debug_trace(void*, unsigned long, unsigned long) const;

protected:
    UInt8 _apple1[0x90 - sizeof(IOService)];
};
static_assert(sizeof(IOMobileFramebuffer) == 0x90);

class IOMobileFramebufferLegacy : public IOMobileFramebuffer
{
    OSDeclareAbstractStructors(IOMobileFramebufferLegacy)

public:
    struct pstatechgreq;
    struct SwapInfoBlob;                                ///< Apple's class passes it on unread, so what is in it is for SwapReport.hpp to say
    void update_swap_info_state_gated(IOMFBSwapIORequest *request, IOMFBSwapCompletionState state);
    void swap_info_notify_dispatch_gated(SwapInfoBlob *);
    virtual void free();
    virtual bool init(OSDictionary*);
    virtual IOReturn setProperties(OSObject*);
    virtual void systemWillShutdown(unsigned int);
    virtual IOService *probe(IOService*, int*);
    virtual bool start(IOService*);
    virtual void stop(IOService*);
    virtual IOWorkLoop *getWorkLoop() const;
    virtual IOReturn newUserClient(task_t, void*, unsigned int, IOUserClient**);
    virtual IOReturn setPowerState(unsigned long, IOService*);
    virtual uint64_t swapping_client_did_start(IOMobileFramebufferUserClient*);
    virtual uint64_t swapping_client_will_stop(IOMobileFramebufferUserClient*);
    virtual uint64_t first_client_open();
    virtual uint64_t last_client_close();
    virtual uint64_t rotate_surface(unsigned int, unsigned int, unsigned int);
    virtual uint64_t default_fb_surface(unsigned int, unsigned int);
    virtual uint64_t get_framebuffer_id();
    virtual uint64_t swap_wait(IOMobileFramebufferUserClient*, unsigned int, unsigned int, unsigned int);
    virtual uint64_t swap_start(unsigned int*, IOUserClient*);
    virtual uint64_t swap_submit(IOMFBSwapRec*, IOUserClient*, unsigned int*);
    virtual uint64_t swap_signal(unsigned int, unsigned int);
    virtual uint64_t set_debug_flags(unsigned int, unsigned int, unsigned int*);
    virtual uint64_t set_flags(unsigned int, unsigned int, unsigned int*);
    virtual uint64_t wait_for_start_complete();
    virtual uint64_t set_display_device(unsigned int);
    virtual uint64_t is_main_display() const;
    virtual uint64_t set_digital_out_mode(unsigned int, unsigned int);
    virtual uint64_t get_digital_out_state(unsigned int*);
    virtual uint64_t set_canvas_size(unsigned int, unsigned int);
    virtual uint64_t get_dot_pitch(unsigned int*);
    virtual uint64_t get_dot_pitch_float(float*);
    virtual uint64_t get_display_area(DisplayArea*);
    virtual uint64_t get_HDCP_downstream_state(UpstreamHeader*);
    virtual uint64_t hdcp_send_request(unsigned char const*, unsigned long, IOMFBNotifyRequestArgs*);
    virtual uint64_t hdcp_get_reply(IOMemoryMap*, unsigned long*);
    virtual uint64_t hdcp_client_will_stop(IOMobileFramebufferUserClient*);
    virtual uint64_t get_protection_options(unsigned long long*);
    virtual uint64_t set_tvout_mode(unsigned int);
    virtual uint64_t set_tvout_signaltype(unsigned int);
    virtual uint64_t set_wss_info(unsigned int, unsigned int);
    virtual uint64_t set_content_flags(unsigned int);
    virtual uint64_t get_gamma_table(IOMFBGammaTable*);
    virtual uint64_t set_gamma_table(IOMFBGammaTable*);
    virtual uint64_t get_matrix(unsigned int, unsigned long long (*) [3][3]) const;
    virtual uint64_t set_matrix(unsigned int, unsigned long long const (*) [3][3]);
    virtual uint64_t set_contrast(float*);
    virtual uint64_t set_white_on_black_mode(unsigned int);
    virtual uint64_t set_color_remap_mode(DisplayColorRemapMode);
    virtual uint64_t get_color_remap_mode(DisplayColorRemapMode*) const;
    virtual uint64_t setBrightnessCorrection(unsigned int);
    virtual uint64_t add_notification(IOMFB_NotificationType, IOMFBNotifyRequest*, IOMFBNotifyRequestArgs*);
    virtual uint64_t remove_notification(IOMFB_NotificationType, IOMFBNotifyRequest*);
    virtual uint64_t set_notify_tag_mask(IOMFB_NotificationType, IOMFBNotifyRequest*, unsigned int);
    virtual uint64_t set_notify_tag_mask_gated(IOMFB_NotificationType, IOMFBNotifyRequest*, unsigned int) = 0;
    virtual uint64_t supported_frame_info(unsigned int, unsigned int*, char (*) [64], unsigned int*) = 0;
    virtual uint64_t crc_notify(unsigned int, unsigned int, unsigned int);
    virtual uint64_t powerstate_notify(bool, bool);
    virtual uint64_t enable_stats(unsigned int);
    virtual uint64_t swap_cancel(unsigned int);
    virtual uint64_t swap_cancel_all(unsigned long long);
    virtual uint64_t swap_cancel_all_get_current(unsigned int*);
    virtual uint64_t swap_get_current(unsigned int*);
    virtual uint64_t surface_is_replaceable(unsigned int, bool*);
    virtual uint64_t kernel_tests(IOMFBKernelTestsArguments*);
    virtual uint64_t splc_set_brightness(unsigned int);
    virtual uint64_t splc_get_brightness(unsigned int*);
    virtual uint64_t set_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char const*, unsigned long);
    virtual uint64_t get_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char*, unsigned long) const;
    virtual uint64_t abort_block(task_t, unsigned int) const;
    virtual uint64_t get_buf_block(task_t, unsigned int, unsigned int, unsigned long long const*, unsigned int, unsigned char const*, unsigned long);
    virtual uint64_t start_task(task_t, unsigned int, IOMFBBigBlock*);
    virtual uint64_t abort_task(task_t, unsigned int);
    virtual uint64_t check_task_status(task_t, unsigned int, IOMFBBigBlock*);
    virtual uint64_t get_block_size(task_t, unsigned int, unsigned int*);
    virtual uint64_t create_gain_map(task_t, IOUserClient*, _IOMFBKernGainMap const*, unsigned int*);
    virtual uint64_t swap_set_color_matrix(IOMFBColorFixedMatrix*, IOMFBColorMatrixFunction, unsigned int);
    virtual uint64_t set_parameter(IOMFBParameterName, unsigned long long const*, unsigned int);
    virtual uint64_t setAPIPowerState(unsigned long, IOService*);
    virtual uint64_t printRegs();
    virtual uint64_t enable_disable_dithering(unsigned int);
    virtual uint64_t enable_disable_video_power_savings(unsigned int);
    virtual uint64_t set_video_dac_gain(unsigned int);
    virtual uint64_t set_line21_data(unsigned int);
    virtual uint64_t enableInternalToExternalMirroring(bool);
    virtual uint64_t getExternalMirroringCapability(IOMFBMirroringCapability*);
    virtual uint64_t setRenderingAngle(float*);
    virtual uint64_t setOverscanSafeRegion(IOMFBOverscanSafeRect*);
    virtual uint64_t set_underrun_color(unsigned int);
    virtual uint64_t announce_next_swap_pts(unsigned long long);
    virtual uint64_t get_current_absolute_time() const;
    virtual uint64_t get_default_surface(task_t, unsigned int*);
    virtual uint64_t get_displayed_surface(task_t, unsigned int*, unsigned int);
    virtual uint64_t factory_portal(void*, task_t) = 0;
    virtual uint64_t executeFactoryConfigurations_gated() = 0;
    virtual uint64_t display_width() const;
    virtual uint64_t display_height() const;
    virtual uint64_t get_display_size(unsigned int*, unsigned int*) const;
    virtual uint64_t get_link_quality();
    virtual uint64_t initIOAVHandlerInternalDisplay();
    virtual uint64_t getDisplayedDataAP() const;
    virtual uint64_t is_dual_pipe_config();
    virtual uint64_t hotPlug_notify(unsigned long long);
    virtual uint64_t hotPlug_notify_gated(unsigned long long, IOMFB_TiledDisplayInfo*, bool);
    virtual uint64_t genlock_error_notify_gated(unsigned long long);
    virtual uint64_t need_swap_notify();
    virtual uint64_t getTiledDisplayInfo(IOMFB_TiledDisplayInfo*);
    virtual uint64_t flush_rtps() const;
    virtual uint64_t aot_enabled();
    virtual uint64_t vmaod_enabled();
    virtual uint64_t in_sleep_media(bool);
    virtual uint64_t on_swap_queued();
    virtual uint64_t delete_gain_map(unsigned int);
    virtual uint64_t flush_cached_state();
    virtual uint64_t set_corner_temps_gated(int const*);
    virtual uint64_t set_postblend_scale_gated(int);
    virtual uint64_t set_color_filter_scale_gated(int);
    virtual uint64_t set_brightness_gated(int);
    virtual uint64_t set_thermal_throttle_cap_gated(unsigned int);
    virtual uint64_t update_bic_gated();
    virtual uint64_t update_lac_gated();
    virtual uint64_t reset_lah_gated();
    virtual uint64_t reset_vsh_comp();
    virtual uint64_t test_control_gated(unsigned long long const*, unsigned int);
    virtual uint64_t disable_calibration_gated(bool);
    virtual uint64_t absolute_time_to_ns(unsigned long long, unsigned long long*) const;
    virtual uint64_t ns_to_absolute_time(unsigned long long, unsigned long long*) const;
    virtual uint64_t presentation_time_feedback(double);
    virtual uint64_t idle_surface_release();
    virtual uint64_t start_hardware();
    virtual uint64_t stop_hardware_gated();
    virtual uint64_t swap_begin_gated();
    virtual uint64_t async_swap_supported() const;
    virtual uint64_t syncRate();
    virtual uint64_t getActivePeriod_us();
    virtual uint64_t swap_begin_async_gated();
    virtual uint64_t swap_complete_gated();
    virtual uint64_t verify_swap(IOMFBSwapIORequest*);
    virtual uint64_t verify_swap_surfaces(IOMFBSwapIORequest*);
    virtual uint64_t do_power_state_change_gated();
    virtual uint64_t create_default_fb_surface();
    virtual uint64_t check_swap_unblocked_gated(IOMFBSwapIORequest*);
    virtual uint64_t deallocate_default_fb_surface();
    virtual uint64_t get_timing_attributes_gated(IOMFB::RefreshTimingAttributes*, bool) const;
    virtual uint64_t system_will_sleep();
    virtual uint64_t writeDebugInfo(OSDictionary*);
    virtual uint64_t printDisplayRegs();
    virtual uint64_t set_crc_notification_state_gated(bool);
    virtual uint64_t set_frame_info_notification_state_gated(IOMFBNotifyRequest*, bool) = 0;
    virtual uint64_t do_swap_info_notify_gated(IOMFBNotifyRequest*, SwapInfoBlob const*) = 0;
    virtual uint64_t do_crc_notify(SwapInfoBlob*);
    virtual uint64_t dropAbortedSwaps_gated(bool);
    virtual uint64_t swapWillChangeDisplayedData(IOMFBSwapIORequest*) const;
    virtual uint64_t dropObsoleteSwaps_gated();
    virtual uint64_t dropSwap_gated(IOMFBSwapIORequest*, bool);
    virtual uint64_t dropNoOpSwaps_gated();
    virtual uint64_t dropDummySwaps_gated();
    virtual uint64_t getDefaultVBLDelta();
    virtual uint64_t updateIdleness_gated(bool);
    virtual uint64_t applyProperty(unsigned int, unsigned int);
    virtual uint64_t exportProperty(unsigned int, unsigned int);
    virtual uint64_t isEdgeAlphaEnabled_gated(__VideoDestEdgeAlpha const*) const;
    virtual uint64_t recordQoSStats(IOMFBSwapInfo*);
    virtual uint64_t computeCanPowerGateDCS(IOMFBSwapIORequest*);
    virtual uint64_t writeDebugInfo_gated(OSDictionary*);
    virtual uint64_t isReplaying() const;
    virtual uint64_t idlePowerGatingSequenceStartedOrEnded_gated();
    virtual uint64_t powerUpDART_gated(bool);
    virtual uint64_t display_edr_factor_changed(float);
    virtual uint64_t set_adaptive_sync_params(unsigned int, unsigned int, bool);
    virtual uint64_t set_external_genlock_gated(bool, unsigned int);
    virtual uint64_t set_temperature_compensation_state_gated(bool);
    virtual uint64_t set_daemon_state_gated(bool);
    virtual uint64_t set_od_threshold_gated(int);
    virtual uint64_t set_vsh_phase_gated(IOMFB_VSH_Phase_Type, unsigned long long, IOMFB_VSH_Forced_Event_Type);
    virtual uint64_t reset_core_analytics_data_gated(IOMFBCoreAnalyticsDataType);
    virtual uint64_t set_aot_1Hz_optimization_features_gated(IOMFB_AOT_1Hz_Feature_Flags, bool);
    virtual uint64_t is_ready_to_notify_power_on() const;
    virtual uint64_t default_fb_surface_gated(unsigned int, unsigned int);
    virtual uint64_t resize_default_fb_surface_gated();
    virtual uint64_t deallocate_default_fb_surface_gated();
    virtual uint64_t finfo_support_io_shared_queue();
    virtual uint64_t notify_swap_done_gated(unsigned int, ::SwapInfoBlob*, unsigned int*, unsigned int) = 0;
    virtual uint64_t notify_crc_ready_gated(unsigned int) = 0;
    virtual uint64_t reprogramDisplayWithDummySwap_gated(IOMFBSwapRequestIntent, IOMFBSwapRec*);
    virtual uint64_t abort_swap_gated(IOMFBSwapIORequest*, IOMFBSwapIORequestHeadName*, IOMFBSwapCompletionState);
    virtual uint64_t keep_swaps_on_disconnect();
    virtual uint64_t computeAndVerifyFinalSubtitleRegions_gated(IOMFBSwapIORequest*);
    virtual uint64_t update_refresh_stats_gated();
    virtual uint64_t set_api_power_state_gated(unsigned long, IOService*);
    virtual uint64_t are_timings_enabled() const = 0;
    virtual uint64_t clear_up_swap_queue_gated();
    virtual uint64_t swap_layer_map(IOMFBSwapIORequest*, unsigned int);
    virtual uint64_t surface_layer_map(IOMFB::AP::DisplayedData*, unsigned int, IOSurface*);
    virtual uint64_t surface_layer_unmap(IOMFB::AP::DisplayedData*, unsigned int);
    virtual uint64_t handle_slp_media_brightness_update();
    virtual uint64_t trigger_fdr_loader();
    virtual uint64_t set_profile();
    virtual uint64_t prepare_dcp_power_change(bool);
    virtual uint64_t do_power_state_change_action_gated(pstatechgreq*, bool);
    virtual uint64_t trigger_pswap_dependent_thread();
    virtual uint64_t send_clamshell_state();
    virtual uint64_t get_shared_disp_property();

protected:
    UInt8 _apple2[0x23a0 - 0x90];
};
static_assert(sizeof(IOMobileFramebufferLegacy) == 0x23a0);

#pragma clang diagnostic pop

#endif /* IOMobileFramebuffer_hpp */
