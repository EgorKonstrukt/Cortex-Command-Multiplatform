#pragma once

#include "UIAnimation.h"
#include "GUIControl.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace RTE::UIAnimation {

	/// Procedurally animates a group of GUI controls together: a staggered eased slide-in on show and an
	/// accelerated slide-out with an optional completion callback on hide. Works for leaf controls and containers
	/// (moving a GUICollectionBox carries its children along).
	class GroupTransition {
	public:
		struct Item {
			GUIControl* Control{nullptr};
			int BaseX{0};
			int BaseY{0};
			float Delay{0.0F};
		};

		enum class Phase {
			Idle,
			Showing,
			Hiding
		};

		/// Registers a control using its current position as its resting position.
		void Add(GUIControl* control, float delay = 0.0F) {
			if (!control) {
				return;
			}
			int x = 0;
			int y = 0;
			int w = 0;
			int h = 0;
			control->GetControlRect(&x, &y, &w, &h);
			Add(control, x, y, delay);
		}

		/// Registers a control with an explicit resting position.
		void Add(GUIControl* control, int baseX, int baseY, float delay = 0.0F) {
			if (!control) {
				return;
			}
			m_Items.push_back(Item{control, baseX, baseY, std::max(0.0F, delay)});
		}

		void Clear() {
			m_Items.clear();
			m_Phase = Phase::Idle;
			m_OnHidden = nullptr;
			m_Elapsed = 0.0F;
		}

		/// Plays a staggered entrance from offset (relative to each item's base position) into the resting layout.
		void StartShow(const RTE::Vector& startOffset, float duration = 0.28F, bool overshoot = true) {
			if (m_Items.empty()) {
				m_Phase = Phase::Idle;
				return;
			}
			m_Offset = startOffset;
			m_Duration = std::max(0.01F, duration);
			m_Elapsed = 0.0F;
			m_Overshoot = overshoot;
			m_OnHidden = nullptr;
			m_Phase = Phase::Showing;
			Apply(0.0F, true);
		}

		/// Slides the group out to offset (relative to each item's base position), then optionally runs a callback.
		void StartHide(const RTE::Vector& endOffset, float duration = 0.16F, std::function<void()> onHidden = nullptr) {
			if (m_Items.empty()) {
				m_Phase = Phase::Idle;
				if (onHidden) {
					onHidden();
				}
				return;
			}
			m_Offset = endOffset;
			m_Duration = std::max(0.01F, duration);
			m_Elapsed = 0.0F;
			m_Overshoot = false;
			m_OnHidden = std::move(onHidden);
			m_Phase = Phase::Hiding;
			Apply(0.0F, false);
		}

		/// Advances the transition. Returns true while still animating.
		bool Update(float deltaTime) {
			if (m_Phase == Phase::Idle) {
				return false;
			}
			m_Elapsed += std::max(0.0F, deltaTime);
			bool allDone = true;
			for (const Item& item: m_Items) {
				const float t = Clamp01((m_Elapsed - item.Delay) / m_Duration);
				if (t < 1.0F) {
					allDone = false;
				}
			}
			Apply(m_Elapsed, m_Phase == Phase::Showing);
			if (allDone) {
				if (m_Phase == Phase::Hiding) {
					m_Phase = Phase::Idle;
					std::function<void()> callback = std::move(m_OnHidden);
					m_OnHidden = nullptr;
					if (callback) {
						callback();
					}
				} else {
					m_Phase = Phase::Idle;
					SnapToBase();
				}
			}
			return m_Phase != Phase::Idle;
		}

		/// Restores every control to its resting position immediately.
		void SnapToBase() {
			for (const Item& item: m_Items) {
				if (item.Control) {
					item.Control->Move(item.BaseX, item.BaseY);
				}
			}
			m_Phase = Phase::Idle;
			m_OnHidden = nullptr;
		}

		bool IsActive() const { return m_Phase != Phase::Idle; }
		bool IsHiding() const { return m_Phase == Phase::Hiding; }
		bool IsShowing() const { return m_Phase == Phase::Showing; }
		bool Empty() const { return m_Items.empty(); }

	private:
		void Apply(float elapsed, bool showing) {
			for (const Item& item: m_Items) {
				if (!item.Control) {
					continue;
				}
				const float t = Clamp01((elapsed - item.Delay) / m_Duration);
				float factor = 0.0F;
				if (showing) {
					const float eased = m_Overshoot ? EaseOutBack(t) : EaseOutCubic(t);
					factor = 1.0F - eased;
				} else {
					const float eased = t * t * t;
					factor = eased;
				}
				const int targetX = item.BaseX + static_cast<int>(std::lround(m_Offset.GetX() * factor));
				const int targetY = item.BaseY + static_cast<int>(std::lround(m_Offset.GetY() * factor));
				int currentX = 0;
				int currentY = 0;
				int currentW = 0;
				int currentH = 0;
				item.Control->GetControlRect(&currentX, &currentY, &currentW, &currentH);
				if (currentX != targetX || currentY != targetY) {
					item.Control->Move(targetX, targetY);
				}
			}
		}

		std::vector<Item> m_Items;
		Phase m_Phase{Phase::Idle};
		RTE::Vector m_Offset;
		float m_Duration{0.28F};
		float m_Elapsed{0.0F};
		bool m_Overshoot{true};
		std::function<void()> m_OnHidden;
	};

} // namespace RTE::UIAnimation
