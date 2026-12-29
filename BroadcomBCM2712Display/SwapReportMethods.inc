// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The methods through which Apple's class and a SwapReport talk to each other.
// Include this inside the body of a subclass of IOMobileFramebufferLegacy, after
// including SwapReportSend.hpp at the top of the file. Access is public afterwards.
//
// The subclass adds two things:
//
//   uint64_t notify_swap_done_gated(unsigned int number, ::SwapInfoBlob *a,
//                                   unsigned int *b, unsigned int c) override
//   {
//       // Its own work for a swap that ends, before or after this line.
//       return reportSwapDone_gated(number, a, b, c);
//   }
//
//   void swapReportAsked();
//       Called once for each display, when a program first asks what it can be
//       told. It runs on that program's thread with the gate open, so it may write
//       to the log. The program waits for it.
//
// Apple declares supported_frame_info and set_notify_tag_mask_gated first in
// IOMobileFramebuffer, a class further up. The declarations that the driver uses must
// do so too. Otherwise the vtable entries are signed with other numbers than Apple's
// code expects, and the first call stops the kernel. See kernel-check.cpp.
//
// If its refresh times are true ones, the subclass calls
// swapReport.setTimesAreTrue(true) before it starts Apple's class. It can read
// swapReport.recordsGivenUp() and swapReport.messagesLost() at any time.

public:
    swap_report::SwapReport swapReport;

    uint64_t supported_frame_info(unsigned int index, unsigned int *count, char (*name)[64],
                                  unsigned int *way) override
    {
        return swapReport.offer(index, count, name, way, [this] { swapReportAsked(); });
    }

    uint64_t finfo_support_io_shared_queue() override { return swapReport.sharedQueueAnswer(); }

    uint64_t set_notify_tag_mask_gated(IOMFB_NotificationType type, IOMFBNotifyRequest *request,
                                       unsigned int mask) override
    {
        return swapReport.setMask(static_cast<uint32_t>(type), request, mask);
    }

    // A program has registered or left. What we keep about it lies in its request.
    uint64_t set_frame_info_notification_state_gated(IOMFBNotifyRequest *, bool) override
    {
        return swap_report::kDone;
    }

    // The class leaves it to the subclass to start the telling. Its dispatch calls
    // do_swap_info_notify_gated for each registered program and passes the pointer to
    // the record on without looking at it (Family 0x276c4).
    uint64_t reportSwapDone_gated(unsigned int number, ::SwapInfoBlob *, unsigned int *, unsigned int)
    {
        const IOMobileFramebufferLegacy *framebuffer = this;
        return swapReport.swapEnded(framebuffer, number, [this](swap_report::SwapRecord &record) {
            swap_info_notify_dispatch_gated(
                reinterpret_cast<IOMobileFramebufferLegacy::SwapInfoBlob *>(&record));
        });
    }

    uint64_t do_swap_info_notify_gated(IOMFBNotifyRequest *request,
                                       const IOMobileFramebufferLegacy::SwapInfoBlob *record) override
    {
        return swapReport.tell(request, reinterpret_cast<const swap_report::SwapRecord *>(record),
                               swap_report::Sender::send);
    }
