#include "GUI.h"
#include "GUIRadioButton.h"
#include "UIAnimation.h"

using namespace RTE;

GUIRadioButton::GUIRadioButton(GUIManager* Manager, GUIControlManager* ControlManager) :
	GUIControl(),
	GUIPanel(Manager),
	m_Image(nullptr),
	m_Checked(false),
	m_Mouseover(false),
	m_Text("") {

	m_ControlID = "RADIOBUTTON";
	m_ControlManager = ControlManager;
	m_Font = 0;
	m_FontColor = 0;
}

void GUIRadioButton::Create(const std::string& Name, int X, int Y, int Width, int Height) {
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

void GUIRadioButton::Create(GUIProperties* Props) {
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
	Props->GetValue("Checked", &m_Checked);
}

void GUIRadioButton::ChangeSkin(GUISkin* Skin) {
	GUIControl::ChangeSkin(Skin);

	// Build the checkbox bitmap
	BuildBitmap();
}

void GUIRadioButton::BuildBitmap() {
	std::string Filename;
	unsigned long ColorIndex = 0;
	int Values[4];

	// Load the image
	m_Skin->GetValue("RadioButton", "Filename", &Filename);
	m_Image = m_Skin->CreateBitmap(Filename);
	if (!m_Image) {
		return;
	}
	// Load the font
	m_Skin->GetValue("RadioButton", "Font", &Filename);
	m_Font = m_Skin->GetFont(Filename);

	m_Skin->GetValue("RadioButton", "FontColor", &m_FontColor);
	m_Skin->GetValue("RadioButton", "FontShadow", &m_FontShadow);
	m_Skin->GetValue("RadioButton", "FontKerning", &m_FontKerning);
	m_FontColor = m_Skin->ConvertColor(m_FontColor, m_Image->GetColorDepth());
	m_Font->CacheColor(m_FontColor);

	// Set the color key
	m_Skin->GetValue("RadioButton", "ColorKeyIndex", &ColorIndex);
	ColorIndex = m_Skin->ConvertColor(ColorIndex, m_Image->GetColorDepth());
	m_Image->SetColorKey(ColorIndex);

	// Load the source image rectangles

	// Base checkbox
	m_Skin->GetValue("RadioButton", "Base", Values, 4);
	SetRect(&m_ImageRects[0], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Mouse over checkbox
	m_Skin->GetValue("RadioButton", "MouseOver", Values, 4);
	SetRect(&m_ImageRects[1], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Normal check
	m_Skin->GetValue("RadioButton", "Check", Values, 4);
	SetRect(&m_ImageRects[2], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);

	// Grayed check (for disabled mode)
	m_Skin->GetValue("RadioButton", "GreyCheck", Values, 4);
	SetRect(&m_ImageRects[3], Values[0], Values[1], Values[0] + Values[2], Values[1] + Values[3]);
}

void GUIRadioButton::Draw(GUIScreen* Screen) {
	if (!m_Image) {
		return;
	}
	// Setup the clipping
	Screen->GetBitmap()->SetClipRect(GetRect());

	// Calculate the y position of the base. Tall (touch) radio buttons scale the graphic up.
	const int baseWidth = m_ImageRects[0].right - m_ImageRects[0].left;
	const int baseHeight = m_ImageRects[0].bottom - m_ImageRects[0].top;
	const bool largeTouchButton = m_Height >= 26 && baseHeight > 0;
	const int boxSize = largeTouchButton ? std::min(m_Height - 2, 30) : baseHeight;
	int YPos = m_Height / 2 - boxSize / 2 + m_Y;

	// Procedural animation: smooth hover growth, press squash, radio dot pop and staggered entrance.
	const double now = UIAnimation::NowSeconds();
	if (m_AnimLastSeen < 0.0 || now - m_AnimLastSeen > 0.18) {
		m_AnimLastTime = static_cast<float>(now);
		m_AnimHover = 0.0F;
		m_AnimPress = 0.0F;
		m_AnimPrevChecked = m_Checked;
		m_AnimCheckStart = now;
		m_AnimAppearStart = now + static_cast<double>(static_cast<float>(((m_Y % 160) + 160) % 160) * 0.0005F);
	}
	m_AnimLastSeen = now;
	const float deltaTime = UIAnimation::FrameDelta(m_AnimLastTime);
	if (m_Checked && !m_AnimPrevChecked) {
		m_AnimCheckStart = now;
	}
	m_AnimPrevChecked = m_Checked;
	m_AnimHover = UIAnimation::ExpSmooth(m_AnimHover, (m_Mouseover || m_GotFocus) && m_Enabled ? 1.0F : 0.0F, 18.0F, deltaTime);
	m_AnimPress = UIAnimation::ExpSmooth(m_AnimPress, IsCaptured() && m_Enabled ? 1.0F : 0.0F, 30.0F, deltaTime);
	const float appear = UIAnimation::EaseOutCubic(static_cast<float>((now - m_AnimAppearStart) / 0.30));
	const float boxScale = (0.86F + 0.14F * appear) * (1.0F + 0.06F * m_AnimHover - 0.10F * m_AnimPress);
	const int slideY = static_cast<int>(std::lround((1.0F - appear) * 7.0F));
	const int scaledBox = std::max(4, static_cast<int>(std::lround(static_cast<float>(boxSize) * boxScale)));
	const int boxX = m_X + (boxSize - scaledBox) / 2;
	const int boxY = YPos + (boxSize - scaledBox) / 2 + slideY;

	// Draw the base
	GUIRect* baseRect = &m_ImageRects[(m_Mouseover || m_GotFocus) ? 1 : 0];
	if (largeTouchButton) {
		m_Image->DrawTransScaledRect(Screen->GetBitmap(), boxX, boxY, scaledBox, scaledBox, baseRect);
	} else {
		m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos + slideY, baseRect);
	}
	// Draw the check
	if (m_Checked) {
		if (m_Enabled) {
			const float popT = UIAnimation::Clamp01(static_cast<float>((now - m_AnimCheckStart) / 0.30));
			const float checkScale = 0.45F + 0.55F * UIAnimation::EaseOutBack(popT);
			const int checkSize = std::max(4, static_cast<int>(std::lround(static_cast<float>(scaledBox) * checkScale)));
			const int checkX = m_X + (boxSize - checkSize) / 2;
			const int checkY = YPos + (boxSize - checkSize) / 2 + slideY;
			m_Image->DrawTransScaledRect(Screen->GetBitmap(), checkX, checkY, checkSize, checkSize, &m_ImageRects[2]);
		}
	}

	// Should show as grayed out and disabled when it is, regardless of checked or not
	if (!m_Enabled) {
		if (largeTouchButton) {
			m_Image->DrawTransScaledRect(Screen->GetBitmap(), boxX, boxY, scaledBox, scaledBox, &m_ImageRects[3]);
		} else {
			m_Image->DrawTrans(Screen->GetBitmap(), m_X, YPos + slideY, &m_ImageRects[3]);
		}
	}

	// Draw the text

	// Add a space to make a gap between checkbox & text
	std::string Text;
	std::string space = " ";
	Text = space.append(m_Text);

	if (m_Font) {
		m_Font->SetColor(m_FontColor);
		m_Font->SetKerning(m_FontKerning);
		const int textX = m_X + boxSize + (largeTouchButton ? 10 : 0);
		m_Font->Draw(Screen->GetBitmap(), textX, m_Y + (m_Height / 2) - (m_Font->GetFontHeight() / 2) - 1 + slideY, Text, m_FontShadow);
	}
	Screen->GetBitmap()->SetClipRect(nullptr);

	GUIPanel::Draw(Screen);
}

void GUIRadioButton::OnMouseDown(int X, int Y, int Buttons, int Modifier) {
	if (Buttons & MOUSE_LEFT) {
		// Push the checkbox down
		CaptureMouse();
		SetFocus();

		AddEvent(GUIEvent::Notification, Pushed, 0);
	}
}

void GUIRadioButton::OnMouseUp(int X, int Y, int Buttons, int Modifier) {
	ReleaseMouse();

	// If the mouse is over the button, add the command to the event queue
	if (PointInside(X, Y) && Buttons & MOUSE_LEFT) {
		SetCheck(true);
	}

	AddEvent(GUIEvent::Notification, UnPushed, 0);
}

void GUIRadioButton::OnMouseEnter(int X, int Y, int Buttons, int Modifier) {
	m_Mouseover = true;
}

void GUIRadioButton::OnMouseLeave(int X, int Y, int Buttons, int Modifier) {
	m_Mouseover = false;
}

GUIPanel* GUIRadioButton::GetPanel() {
	return this;
}

void GUIRadioButton::Move(int X, int Y) {
	GUIPanel::SetPositionAbs(X, Y);
}

void GUIRadioButton::Resize(int Width, int Height) {
	// Make sure the control isn't too small
	Width = std::max(Width, m_MinWidth);
	Height = std::max(Height, m_MinHeight);

	GUIPanel::SetSize(Width, Height);

	// Rebuild the bitmap
	BuildBitmap();
}

void GUIRadioButton::GetControlRect(int* X, int* Y, int* Width, int* Height) {
	GUIPanel::GetRect(X, Y, Width, Height);
}

void GUIRadioButton::StoreProperties() {
	m_Properties.AddVariable("Text", m_Text);
	m_Properties.AddVariable("Checked", m_Checked);
}

void GUIRadioButton::SetCheck(bool Check) {
	// Nothing to do if already in the same state
	if (m_Checked == Check) {
		return;
	}

	m_Checked = Check;

	AddEvent(GUIEvent::Notification, Changed, Check);

	// Don't worry if we are not checked
	if (!m_Checked) {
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
					GUIRadioButton* R = (GUIRadioButton*)C;
					R->SetCheck(false);
				}
			}
		}
	}
}

bool GUIRadioButton::GetCheck() const {
	return m_Checked;
}

void GUIRadioButton::SetText(const std::string& Text) {
	m_Text = Text;
}

const std::string& GUIRadioButton::GetText() const {
	return m_Text;
}

void GUIRadioButton::ApplyProperties(GUIProperties* Props) {
	GUIControl::ApplyProperties(Props);

	m_Properties.GetValue("Text", &m_Text);
	m_Properties.GetValue("Checked", &m_Checked);
}
