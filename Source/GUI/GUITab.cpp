#include "GUI.h"
#include "GUITab.h"
#include "UIAnimation.h"

using namespace RTE;

GUITab::GUITab(GUIManager* Manager, GUIControlManager* ControlManager) :
	GUIControl(),
	GUIPanel(Manager),
	m_Image(nullptr),
	m_Selected(false),
	m_Mouseover(false),
	m_Text("") {

	m_ControlID = "TAB";
	m_ControlManager = ControlManager;
	m_Font = nullptr;
	m_FontColor = 0;
}

void GUITab::Create(const std::string& Name, int X, int Y, int Width, int Height) {
	GUIControl::Create(Name, X, Y, Width, Height);

	// Minimum size of the control
	m_MinWidth = 40;
	m_MinHeight = 10;

	// Default size of the control
	m_DefWidth = 60;
	m_DefHeight = 16;

	// Setup the panel
	m_X = X;
	m_Y = Y;
	m_Width = m_DefWidth;
	m_Height = m_DefHeight;

	if (Width != -1) {
		m_Width = Width;
	}
	if (Height != -1) {
		m_Height = Height;
	}

	// Make sure the button isn't too small
	m_Width = std::max(m_Width, m_MinWidth);
	m_Height = std::max(m_Height, m_MinHeight);
}

void GUITab::Create(GUIProperties* Props) {
	GUIControl::Create(Props);

	// Minimum size of the control
	m_MinWidth = 40;
	m_MinHeight = 10;

	// Default size of the control
	m_DefWidth = 60;
	m_DefHeight = 16;

	// Setup the panel
	GUIPanel::LoadProperties(Props);

	// Make sure the button isn't too small
	m_Width = std::max(m_Width, m_MinWidth);
	m_Height = std::max(m_Height, m_MinHeight);

	// Get the values
	Props->GetValue("Text", &m_Text);
	Props->GetValue("Checked", &m_Selected);
}

void GUITab::ChangeSkin(GUISkin* Skin) {
	GUIControl::ChangeSkin(Skin);

	// Build the checkbox bitmap
	BuildBitmap();
}

void GUITab::BuildBitmap() {
	std::string Filename;
	unsigned long ColorIndex = 0;
	int Values[4];

	// Load the image
	m_Skin->GetValue("Tab", "Filename", &Filename);
	m_Image = m_Skin->CreateBitmap(Filename);
	if (!m_Image) {
		return;
	}

	// Load the font
	m_Skin->GetValue("Tab", "Font", &Filename);
	m_Font = m_Skin->GetFont(Filename);

	m_Skin->GetValue("Tab", "FontColor", &m_FontColor);
	m_Skin->GetValue("Tab", "FontShadow", &m_FontShadow);
	m_Skin->GetValue("Tab", "FontKerning", &m_FontKerning);
	m_FontColor = m_Skin->ConvertColor(m_FontColor, m_Image->GetColorDepth());
	m_Font->CacheColor(m_FontColor);

	// Set the color key
	m_Skin->GetValue("Tab", "ColorKeyIndex", &ColorIndex);
	ColorIndex = m_Skin->ConvertColor(ColorIndex, m_Image->GetColorDepth());
	m_Image->SetColorKey(ColorIndex);

	// Load the source image rectangles

	// Base checkbox
	m_Skin->GetValue("Tab", "Base", Values, 4);
	SetRect(&m_ImageRects[0], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Mouse over checkbox
	m_Skin->GetValue("Tab", "MouseOver", Values, 4);
	SetRect(&m_ImageRects[1], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Selected
	m_Skin->GetValue("Tab", "Selected", Values, 4);
	SetRect(&m_ImageRects[2], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Grayed out tab (for disabled mode)
	m_Skin->GetValue("Tab", "Disabled", Values, 4);
	SetRect(&m_ImageRects[3], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);
}

void GUITab::Draw(GUIScreen* Screen) {
	if (!m_Image) {
		return;
	}

	// Setup the clipping
	Screen->GetBitmap()->SetClipRect(GetRect());

	const int baseHeight = m_ImageRects[0].bottom - m_ImageRects[0].top;
	const bool largeTouchTab = m_Height >= 26 && baseHeight > 0;

	if (largeTouchTab) {
		// Touch tabs are much taller than the 19px pixel-art skin rows. Stretching those sprites scales the borders by different
		// amounts horizontally and vertically (crooked, uneven frame), so draw crisp uniform native-style panels instead.
		const double now = UIAnimation::NowSeconds();
		if (m_AnimLastSeen < 0.0 || now - m_AnimLastSeen > 0.18) {
			m_AnimLastTime = static_cast<float>(now);
			m_AnimSelect = 0.0F;
			m_AnimHover = 0.0F;
			m_AnimPrevSelected = m_Selected;
		}
		m_AnimLastSeen = now;
		const float deltaTime = UIAnimation::FrameDelta(m_AnimLastTime);
		if (m_AnimPrevSelected != m_Selected) {
			m_AnimSelect = m_Selected ? 0.0F : 1.0F;
			m_AnimPrevSelected = m_Selected;
		}
		const float selectTarget = (m_Enabled && m_Selected) ? 1.0F : 0.0F;
		m_AnimSelect = UIAnimation::ExpSmooth(m_AnimSelect, selectTarget, 16.0F, deltaTime);
		const float hoverTarget = (m_Enabled && !m_Selected && (m_Mouseover || m_GotFocus)) ? 1.0F : 0.0F;
		m_AnimHover = UIAnimation::ExpSmooth(m_AnimHover, hoverTarget, 18.0F, deltaTime);

		const int colorDepth = Screen->GetBitmap()->GetColorDepth();
		auto skinColor = [&](int r, int g, int b) -> unsigned long {
			return m_Skin->ConvertColor(makecol(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255)), colorDepth);
		};
		GUIBitmap* screenBitmap = Screen->GetBitmap();
		const float phase = UIAnimation::PhaseFor(this);
		const float time = static_cast<float>(now);
		const float breathe = UIAnimation::Pulse(time, 2.2F, phase);
		const unsigned long outerColor = skinColor(24, 28, 55);
		int fillR = 12;
		int fillG = 20;
		int fillB = 39;
		int innerR = 77;
		int innerG = 78;
		int innerB = 111;
		float glassAlpha = 148.0F + m_AnimHover * 14.0F;
		if (m_Enabled && m_Selected) {
			const float lift = 1.0F + 0.035F * breathe;
			fillR = static_cast<int>(59.0F * lift);
			fillG = static_cast<int>(65.0F * lift);
			fillB = static_cast<int>(83.0F * lift);
			innerR = 108 + static_cast<int>(std::lround(12.0F * m_AnimSelect + 8.0F * breathe));
			innerG = 118 + static_cast<int>(std::lround(10.0F * m_AnimSelect + 8.0F * breathe));
			innerB = 168 + static_cast<int>(std::lround(8.0F * m_AnimSelect + 6.0F * breathe));
			glassAlpha = 150.0F + 16.0F * m_AnimSelect + 7.0F * breathe;
		} else if (!m_Enabled) {
			innerR = 58;
			innerG = 61;
			innerB = 83;
		} else {
			// Hover smoothly brightens the unselected tab frame.
			innerR += static_cast<int>(std::lround(31.0F * m_AnimHover));
			innerG += static_cast<int>(std::lround(40.0F * m_AnimHover));
			innerB += static_cast<int>(std::lround(57.0F * m_AnimHover));
		}
		const unsigned long fillColor = skinColor(fillR, fillG, fillB);
		const unsigned long innerColor = skinColor(innerR, innerG, innerB);
		// Uniform 1px outer + 1px inner frame (2 logical px total on every side). The fill is a frosted-glass marker
		// (intermediate alpha) so it becomes translucent and blurred when the option is enabled, and the plain tint when disabled.
		screenBitmap->DrawRectangle(m_X, m_Y, m_Width, m_Height, outerColor, true);
		screenBitmap->DrawRectangle(m_X + 1, m_Y + 1, m_Width - 2, m_Height - 2, innerColor, true);
		screenBitmap->DrawGlassRectangle(m_X + 2, m_Y + 2, m_Width - 4, m_Height - 4, fillColor, static_cast<unsigned char>(std::clamp(glassAlpha, 1.0F, 239.0F)));

		// Selected tab gets an animated accent bar that grows from the center and gently breathes.
		if (m_Enabled && m_Selected && m_AnimSelect > 0.001F) {
			const int accentHeight = std::max(2, m_Height / 22);
			const int fullWidth = std::max(4, m_Width - 12);
			const int accentWidth = std::max(2, static_cast<int>(std::lround(static_cast<float>(fullWidth) * UIAnimation::EaseOutCubic(m_AnimSelect))));
			const int accentX = m_X + (m_Width - accentWidth) / 2;
			const int accentY = m_Y + m_Height - accentHeight - 2;
			const int glow = static_cast<int>(std::lround(14.0F * breathe));
			const unsigned long accentColor = skinColor(246 + glow / 2, 226 + glow, 97 + glow);
			screenBitmap->DrawRectangle(accentX - 1, accentY - 1, accentWidth + 2, accentHeight + 2, skinColor(24, 28, 55), true);
			screenBitmap->DrawRectangle(accentX, accentY, accentWidth, accentHeight, accentColor, true);
		}

		if (m_Font) {
			m_Font->SetColor(m_FontColor);
			m_Font->SetKerning(m_FontKerning);
			const int textWidth = m_Font->CalculateWidth(m_Text);
			const int textHeight = m_Font->GetFontHeight();
			const int textX = m_X + std::max(8, (m_Width - textWidth) / 2);
			// Selected tabs get a tiny procedural lift while become active.
			const int lift = m_Enabled && m_Selected ? static_cast<int>(std::lround(1.5F * m_AnimSelect)) : 0;
			const int textY = m_Y + (m_Height - textHeight) / 2 - lift;
			m_Font->Draw(screenBitmap, textX, textY, m_Text, m_FontShadow);
		}
		screenBitmap->SetClipRect(0);
		GUIPanel::Draw(Screen);
		return;
	}

	// Draw the base
	int YPos = m_Height / 2 - baseHeight / 2 + m_Y;
	m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos, &m_ImageRects[0]);

	// Draw the selected one
	if (m_Selected) {
		if (m_Enabled) {
			m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos, &m_ImageRects[2]);
		}
	}

	// If highlighted, draw that
	if (m_Mouseover || m_GotFocus) {
		m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos, &m_ImageRects[1]);
	} else if (!m_Enabled) {
		m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos, &m_ImageRects[3]);
	}

	// Draw the text
	std::string Text;
	std::string space = " ";
	Text = space.append(m_Text);

	if (m_Font) {
		m_Font->SetColor(m_FontColor);
		m_Font->SetKerning(m_FontKerning);
		// TODO: DONT HARDCODE TEXT OFFSET
		m_Font->Draw(Screen->GetBitmap(), m_X + 4, m_Y + (m_Height / 2) - (m_Font->GetFontHeight() / 2) - 1, Text, m_FontShadow);
	}
	Screen->GetBitmap()->SetClipRect(0);

	GUIPanel::Draw(Screen);
}

void GUITab::OnMouseDown(int X, int Y, int Buttons, int Modifier) {
	if (Buttons & MOUSE_LEFT) {
		// Push the checkbox down
		CaptureMouse();
		SetFocus();

		AddEvent(GUIEvent::Notification, Pushed, 0);
	}
}

void GUITab::OnMouseUp(int X, int Y, int Buttons, int Modifier) {
	ReleaseMouse();

	// If the mouse is over the button, add the command to the event queue
	if (PointInside(X, Y) && Buttons & MOUSE_LEFT) {
		SetCheck(true);
	}

	AddEvent(GUIEvent::Notification, UnPushed, 0);
}

void GUITab::OnMouseEnter(int X, int Y, int Buttons, int Modifier) {
	m_Mouseover = true;
	AddEvent(GUIEvent::Notification, Hovered, 0);
}

void GUITab::OnMouseLeave(int X, int Y, int Buttons, int Modifier) {
	m_Mouseover = false;
}

GUIPanel* GUITab::GetPanel() {
	return this;
}

void GUITab::Move(int X, int Y) {
	GUIPanel::SetPositionAbs(X, Y);
}

void GUITab::Resize(int Width, int Height) {
	// Make sure the control isn't too small
	Width = std::max(Width, m_MinWidth);
	Height = std::max(Height, m_MinHeight);

	GUIPanel::SetSize(Width, Height);

	// Rebuild the bitmap
	BuildBitmap();
}

void GUITab::GetControlRect(int* X, int* Y, int* Width, int* Height) {
	GUIPanel::GetRect(X, Y, Width, Height);
}

void GUITab::StoreProperties() {
	m_Properties.AddVariable("Text", m_Text);
	m_Properties.AddVariable("Selected", m_Selected);
}

void GUITab::SetCheck(bool Check) {
	// Nothing to do if already in the same state
	if (m_Selected == Check) {
		return;
	}
	m_Selected = Check;

	AddEvent(GUIEvent::Notification, Changed, Check);

	// Don't worry if we are not checked
	if (!m_Selected) {
		return;
	}

	// Go through all my RadioButton siblings and un-check them
	if (m_ControlParent) {
		std::vector<GUIControl*>::iterator it;
		std::vector<GUIControl*>* Children = m_ControlParent->GetChildren();

		for (it = Children->begin(); it != Children->end(); it++) {
			GUIControl* C = *it;
			if (C) {
				// Make sure this is not me
				if (C->GetPanel() && GetPanel() && C->GetPanel()->GetPanelID() == GetPanel()->GetPanelID()) {
					continue;
				}
				// Make sure the control is a radio button
				if (C->GetID().compare(GetID()) == 0) {
					GUITab* R = (GUITab*)C;
					R->SetCheck(false);
				}
			}
		}
	}
}

bool GUITab::GetCheck() const {
	return m_Selected;
}

void GUITab::SetText(const std::string& Text) {
	m_Text = Text;
}

const std::string& GUITab::GetText() const {
	return m_Text;
}

void GUITab::ApplyProperties(GUIProperties* Props) {
	GUIControl::ApplyProperties(Props);

	m_Properties.GetValue("Text", &m_Text);
	m_Properties.GetValue("Selected", &m_Selected);
}
