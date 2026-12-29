// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// Holds a few IOSurfaces, each with a read-only mapping of its memory in the kernel and the driver's notes.
//
// Declare the class IOSurface before including this. One call at a time for each object.
//
//   Notes   a plain struct; Notes{} is "blank".
//   Owner   has  void surfaceGoes(IOSurface *surface, Notes &notes)
//           It is called once for every surface that goes, while its bytes and notes are still there; and so
//           for one that has got other memory: that surface stays, or comes to nothing if the new memory cannot
//           be mapped, but these bytes end and the notes are blank after it.
//           It must not call the holder. If it is private, make SurfaceHolder a friend.

#ifndef SURFACE_HOLDER_HPP
#define SURFACE_HOLDER_HPP

#include <stdint.h>
#include <IOKit/IOMemoryDescriptor.h>

template <class Notes, class Owner>
class SurfaceHolder {
public:
	static constexpr uint32_t kMostHeld = 6;
	static constexpr uint32_t kRestingCalls = 256; // a surface may miss this many calls and is still held

	static_assert(kMostHeld >= 2, "the screen's picture and the pointer's image are read together");
	static_assert(__is_trivially_copyable(Notes) && __is_trivially_destructible(Notes), "Notes is a plain struct");

	// All zero if the surface cannot be read now.
	struct Reading {
		const uint8_t *bytes = nullptr;
		uint64_t length = 0;
		Notes *notes = nullptr;

		explicit operator bool() const { return bytes != nullptr; }
	};

	SurfaceHolder() = default;
	SurfaceHolder(const SurfaceHolder &) = delete;
	SurfaceHolder &operator=(const SurfaceHolder &) = delete;

	// Valid until this surface goes. A new surface has blank notes.
	Reading ask(IOSurface *surface, Owner &owner)
	{
		if (!surface) {
			return {};
		}

		// Each call makes one surface the youngest and all others older by one, so no two have the same
		// rest, and at most one can pass the limit in a call. No rest ever grows beyond the limit plus one.
		Slot *known = nullptr;
		Slot *tooOld = nullptr;
#pragma clang loop unroll(full) // -Os would keep the loop, and that takes half as long again
		for (Slot &slot : slots) {
			if (!slot.surface) {
				continue;
			}
			if (slot.surface == surface) {
				slot.rest = 0;
				known = &slot;
			} else if (++slot.rest > kRestingCalls) {
				tooOld = &slot;
			}
		}
		if (tooOld) {
			letGo(*tooOld, owner);
		}

		IOMemoryDescriptor *memory = surface->getMemoryDescriptor();
		if (known && known->memory == memory) {
			return known->reading();
		}
		return map(surface, memory, known, owner);
	}

	bool holds(const IOSurface *surface) const { return find(surface) != nullptr; }

	// Lent: retain it to keep it.
	IOMemoryMap *mapping(const IOSurface *surface) const
	{
		const Slot *slot = find(surface);
		return slot ? slot->mapping : nullptr;
	}

	void forget(IOSurface *surface, Owner &owner)
	{
		if (const Slot *slot = find(surface)) {
			letGo(slots[slot - slots], owner);
		}
	}

	// Call this before the holder ends.
	void forgetAll(Owner &owner)
	{
		for (Slot &slot : slots) {
			if (slot.surface) {
				letGo(slot, owner);
			}
		}
	}

private:
	struct Slot {
		IOSurface *surface = nullptr; // null: free
		IOMemoryDescriptor *memory = nullptr;
		IOMemoryMap *mapping = nullptr;
		const uint8_t *bytes = nullptr;
		uint64_t length = 0;
		uint32_t rest = 0; // calls for others since this one was asked for
		Notes notes{};

		Reading reading() { return { bytes, length, &notes }; }
	};

	const Slot *find(const IOSurface *surface) const
	{
		if (surface) {
			for (const Slot &slot : slots) {
				if (slot.surface == surface) {
					return &slot;
				}
			}
		}
		return nullptr;
	}

	// "known" is the surface's slot if it is held with other memory than this.
	__attribute__((noinline))
	Reading map(IOSurface *surface, IOMemoryDescriptor *memory, Slot *known, Owner &owner)
	{
		if (memory) {
			memory->retain();
		}
		if (known) {
			// The reference on the surface stays: it may be the last one, and the surface is still needed.
			endContents(*known, owner);
		}

		IOMemoryMap *mapping = memory ? memory->map(kIOMapReadOnly) : nullptr;
		const uint64_t address = mapping ? mapping->getVirtualAddress() : 0;
		const uint64_t length = mapping ? mapping->getLength() : 0;

		if (!address || !length) {
			if (mapping) {
				mapping->release();
			}
			if (memory) {
				memory->release();
			}
			if (known) {
				known->surface = nullptr;
				surface->release();
			}
			return {};
		}

		Slot &slot = known ? *known : freeSlot(owner);
		if (!known) {
			surface->retain();
			slot.surface = surface;
		}
		slot.memory = memory;
		slot.mapping = mapping;
		slot.bytes = reinterpret_cast<const uint8_t *>(address);
		slot.length = length;
		slot.rest = 0;
		return slot.reading();
	}

	__attribute__((always_inline)) // for a small stack
	Slot &freeSlot(Owner &owner)
	{
		Slot *oldest = &slots[0];
		for (Slot &slot : slots) {
			if (!slot.surface) {
				return slot;
			}
			if (slot.rest > oldest->rest) {
				oldest = &slot;
			}
		}
		letGo(*oldest, owner);
		return *oldest;
	}

	__attribute__((always_inline)) // for a small stack
	void letGo(Slot &slot, Owner &owner)
	{
		endContents(slot, owner);
		IOSurface *surface = slot.surface;
		slot.surface = nullptr;
		surface->release();
	}

	// Everything but the reference on the surface, which has to be the last to go.
	__attribute__((noinline))
	void endContents(Slot &slot, Owner &owner)
	{
		owner.surfaceGoes(slot.surface, slot.notes);
		slot.notes = Notes{};
		slot.mapping->release();
		slot.mapping = nullptr;
		slot.memory->release();
		slot.memory = nullptr;
		slot.bytes = nullptr;
		slot.length = 0;
	}

	Slot slots[kMostHeld];
};

#endif
