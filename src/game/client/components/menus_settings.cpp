/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "menus.h"

#include <base/dbg.h>
#include <base/io.h>
#include <base/math.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/animstate.h>
#include <game/client/components/menu_background.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <iomanip>
#include <sstream>

void CMenus::SetNeedSendInfo()
{
	if(m_Dummy)
		m_NeedSendDummyinfo = true;
	else
		m_NeedSendinfo = true;
}

void CMenus::RenderSettings(CUIRect MainView)
{
	// render background
	CUIRect Button, TabBar, RestartBar;
	MainView.VSplitRight(120.0f, &MainView, &TabBar);
	MainView.Draw(ms_ColorTabbarActive, IGraphics::CORNER_B, 10.0f);
	MainView.Margin(20.0f, &MainView);

	const bool NeedRestart = m_NeedRestartGraphics || m_NeedRestartSound || m_NeedRestartUpdate;
	if(NeedRestart)
	{
		MainView.HSplitBottom(20.0f, &MainView, &RestartBar);
		MainView.HSplitBottom(10.0f, &MainView, nullptr);
	}

	TabBar.HSplitTop(50.0f, &Button, &TabBar);
	Button.Draw(ms_ColorTabbarActive, IGraphics::CORNER_BR, 10.0f);

	struct CSettingsTab
	{
		int m_Page;
		const char *m_pLabel;
	};
	const CSettingsTab aTabs[] = {
		{SETTINGS_LANGUAGE, Localize("Language")},
		{SETTINGS_GENERAL, Localize("General")},
		{SETTINGS_PLAYER, Localize("Player")},
		{SETTINGS_TEE, Client()->IsSixup() ? "Tee 0.7" : Localize("Tee")},
		{SETTINGS_APPEARANCE, Localize("Appearance")},
		{SETTINGS_CONTROLS, Localize("Controls")},
		{SETTINGS_GRAPHICS, Localize("Graphics")},
		{SETTINGS_SOUND, Localize("Sound")},
		{SETTINGS_DDNET, Localize("DDNet")},
		{SETTINGS_ASSETS, Localize("Assets")},
		{SETTINGS_PROFILES, Localize("Profiles")},
		{SETTINGS_KRX, "KRX"},
		{SETTINGS_CREDITS, Localize("Credits")},
	};
	// Keep saved page IDs stable, including Profiles after the retired Other page.
	static_assert(std::size(aTabs) + 1 == SETTINGS_LENGTH);
	if(g_Config.m_UiSettingsPage == SETTINGS_OTHER)
	{
		g_Config.m_UiSettingsPage = SETTINGS_KRX;
		g_Config.m_KrxMenuTab = 5;
	}
	static CButtonContainer s_aTabButtons[SETTINGS_LENGTH];

	for(const auto &[Page, pLabel] : aTabs)
	{
		TabBar.HSplitTop(10.0f, nullptr, &TabBar);
		TabBar.HSplitTop(26.0f, &Button, &TabBar);
		if(DoButton_MenuTab(&s_aTabButtons[Page], pLabel, g_Config.m_UiSettingsPage == Page, &Button, IGraphics::CORNER_R, &m_aAnimatorsSettingsTab[Page]))
			g_Config.m_UiSettingsPage = Page;
	}

	if(g_Config.m_UiSettingsPage == SETTINGS_LANGUAGE)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_LANGUAGE);
		RenderLanguageSettings(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_GENERAL)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_GENERAL);
		RenderSettingsGeneral(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_PLAYER)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_PLAYER);
		RenderSettingsPlayer(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_TEE)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_TEE);
		if(Client()->IsSixup())
			RenderSettingsTee7(MainView);
		else
			RenderSettingsTee(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_PROFILES)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_TEE);
		RenderSettingsProfiles(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_APPEARANCE)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_APPEARANCE);
		RenderSettingsAppearance(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_CONTROLS)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_CONTROLS);
		m_MenusSettingsControls.Render(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_GRAPHICS)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_GRAPHICS);
		RenderSettingsGraphics(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_SOUND)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_SOUND);
		RenderSettingsSound(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_DDNET)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_DDNET);
		RenderSettingsDDNet(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_ASSETS)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_ASSETS);
		RenderSettingsAssets(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_KRX)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_RESERVED0);
		RenderSettingsKrx(MainView);
	}
	else if(g_Config.m_UiSettingsPage == SETTINGS_CREDITS)
	{
		GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_CREDITS);
		RenderSettingsCredits(MainView);
	}
	else
	{
		dbg_assert_failed("ui_settings_page invalid");
	}

	if(NeedRestart)
	{
		CUIRect RestartWarning, RestartButton;
		RestartBar.VSplitRight(125.0f, &RestartWarning, &RestartButton);
		RestartWarning.VSplitRight(10.0f, &RestartWarning, nullptr);
		if(m_NeedRestartUpdate)
		{
			TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
			Ui()->DoLabel(&RestartWarning, Localize("DDNet Client needs to be restarted to complete update!"), 14.0f, TEXTALIGN_ML);
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			Ui()->DoLabel(&RestartWarning, Localize("You must restart the game for all settings to take effect."), 14.0f, TEXTALIGN_ML);
		}

		static CButtonContainer s_RestartButton;
		if(DoButton_Menu(&s_RestartButton, Localize("Restart"), 0, &RestartButton))
		{
			if(Client()->State() == IClient::STATE_ONLINE || GameClient()->Editor()->HasUnsavedData())
			{
				m_Popup = POPUP_RESTART;
			}
			else
			{
				Client()->Restart();
			}
		}
	}
}

bool CMenus::RenderHslaScrollbars(CUIRect *pRect, unsigned int *pColor, bool Alpha, float DarkestLight)
{
	const unsigned PrevPackedColor = *pColor;
	ColorHSLA Color(*pColor, Alpha);
	const ColorHSLA OriginalColor = Color;
	const char *apLabels[] = {Localize("Hue"), Localize("Sat."), Localize("Lht."), Localize("Alpha")};
	const float SizePerEntry = 20.0f;
	const float MarginPerEntry = 5.0f;
	const float PreviewMargin = 2.5f;
	const float PreviewHeight = 40.0f + 2 * PreviewMargin;
	const float OffY = (SizePerEntry + MarginPerEntry) * (3 + (Alpha ? 1 : 0)) - PreviewHeight;

	CUIRect Preview;
	pRect->VSplitLeft(PreviewHeight, &Preview, pRect);
	Preview.HSplitTop(OffY / 2.0f, nullptr, &Preview);
	Preview.HSplitTop(PreviewHeight, &Preview, nullptr);

	Preview.Draw(ColorRGBA(0.15f, 0.15f, 0.15f, 1.0f), IGraphics::CORNER_ALL, 4.0f + PreviewMargin);
	Preview.Margin(PreviewMargin, &Preview);
	Preview.Draw(color_cast<ColorRGBA>(Color.UnclampLighting(DarkestLight)), IGraphics::CORNER_ALL, 4.0f + PreviewMargin);

	auto &&RenderHueRect = [&](CUIRect *pColorRect) {
		float CurXOff = pColorRect->x;
		const float SizeColor = pColorRect->w / 6;

		// red to yellow
		{
			Graphics()->SetColor4(
				ColorRGBA(1, 0, 0, 1),
				ColorRGBA(1, 1, 0, 1),
				ColorRGBA(1, 1, 0, 1),
				ColorRGBA(1, 0, 0, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}

		// yellow to green
		CurXOff += SizeColor;
		{
			Graphics()->SetColor4(
				ColorRGBA(1, 1, 0, 1),
				ColorRGBA(0, 1, 0, 1),
				ColorRGBA(0, 1, 0, 1),
				ColorRGBA(1, 1, 0, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}

		CurXOff += SizeColor;
		// green to turquoise
		{
			Graphics()->SetColor4(
				ColorRGBA(0, 1, 0, 1),
				ColorRGBA(0, 1, 1, 1),
				ColorRGBA(0, 1, 1, 1),
				ColorRGBA(0, 1, 0, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}

		CurXOff += SizeColor;
		// turquoise to blue
		{
			Graphics()->SetColor4(
				ColorRGBA(0, 1, 1, 1),
				ColorRGBA(0, 0, 1, 1),
				ColorRGBA(0, 0, 1, 1),
				ColorRGBA(0, 1, 1, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}

		CurXOff += SizeColor;
		// blue to purple
		{
			Graphics()->SetColor4(
				ColorRGBA(0, 0, 1, 1),
				ColorRGBA(1, 0, 1, 1),
				ColorRGBA(1, 0, 1, 1),
				ColorRGBA(0, 0, 1, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}

		CurXOff += SizeColor;
		// purple to red
		{
			Graphics()->SetColor4(
				ColorRGBA(1, 0, 1, 1),
				ColorRGBA(1, 0, 0, 1),
				ColorRGBA(1, 0, 0, 1),
				ColorRGBA(1, 0, 1, 1));

			IGraphics::CFreeformItem Freeform(
				CurXOff, pColorRect->y,
				CurXOff + SizeColor, pColorRect->y,
				CurXOff, pColorRect->y + pColorRect->h,
				CurXOff + SizeColor, pColorRect->y + pColorRect->h);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}
	};

	auto &&RenderSaturationRect = [&](CUIRect *pColorRect, const ColorRGBA &CurColor) {
		ColorHSLA LeftColor = color_cast<ColorHSLA>(CurColor);
		ColorHSLA RightColor = color_cast<ColorHSLA>(CurColor);

		LeftColor.s = 0.0f;
		RightColor.s = 1.0f;

		const ColorRGBA LeftColorRGBA = color_cast<ColorRGBA>(LeftColor);
		const ColorRGBA RightColorRGBA = color_cast<ColorRGBA>(RightColor);

		Graphics()->SetColor4(LeftColorRGBA, RightColorRGBA, RightColorRGBA, LeftColorRGBA);

		IGraphics::CFreeformItem Freeform(
			pColorRect->x, pColorRect->y,
			pColorRect->x + pColorRect->w, pColorRect->y,
			pColorRect->x, pColorRect->y + pColorRect->h,
			pColorRect->x + pColorRect->w, pColorRect->y + pColorRect->h);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);
	};

	auto &&RenderLightingRect = [&](CUIRect *pColorRect, const ColorRGBA &CurColor) {
		ColorHSLA LeftColor = color_cast<ColorHSLA>(CurColor);
		ColorHSLA RightColor = color_cast<ColorHSLA>(CurColor);

		LeftColor.l = DarkestLight;
		RightColor.l = 1.0f;

		const ColorRGBA LeftColorRGBA = color_cast<ColorRGBA>(LeftColor);
		const ColorRGBA RightColorRGBA = color_cast<ColorRGBA>(RightColor);

		Graphics()->SetColor4(LeftColorRGBA, RightColorRGBA, RightColorRGBA, LeftColorRGBA);

		IGraphics::CFreeformItem Freeform(
			pColorRect->x, pColorRect->y,
			pColorRect->x + pColorRect->w, pColorRect->y,
			pColorRect->x, pColorRect->y + pColorRect->h,
			pColorRect->x + pColorRect->w, pColorRect->y + pColorRect->h);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);
	};

	auto &&RenderAlphaRect = [&](CUIRect *pColorRect, const ColorRGBA &CurColorFull) {
		const ColorRGBA LeftColorRGBA = color_cast<ColorRGBA>(color_cast<ColorHSLA>(CurColorFull).WithAlpha(0.0f));
		const ColorRGBA RightColorRGBA = color_cast<ColorRGBA>(color_cast<ColorHSLA>(CurColorFull).WithAlpha(1.0f));

		Graphics()->SetColor4(LeftColorRGBA, RightColorRGBA, RightColorRGBA, LeftColorRGBA);

		IGraphics::CFreeformItem Freeform(
			pColorRect->x, pColorRect->y,
			pColorRect->x + pColorRect->w, pColorRect->y,
			pColorRect->x, pColorRect->y + pColorRect->h,
			pColorRect->x + pColorRect->w, pColorRect->y + pColorRect->h);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);
	};

	for(int i = 0; i < 3 + Alpha; i++)
	{
		CUIRect Button, Label;
		pRect->HSplitTop(SizePerEntry, &Button, pRect);
		pRect->HSplitTop(MarginPerEntry, nullptr, pRect);
		Button.VSplitLeft(140.0f, &Label, &Button);
		Label.VMargin(10.0f, &Label);

		Button.Draw(ColorRGBA(0.15f, 0.15f, 0.15f, 1.0f), IGraphics::CORNER_ALL, 1.0f);

		CUIRect Rail;
		Button.Margin(2.0f, &Rail);

		char aBuf[32];

		// Hue
		if(i == 0)
			str_format(aBuf, sizeof(aBuf), "%s: %.1f° (%03d)", apLabels[i], Color[i] * 360.0f, round_to_int(Color[i] * 255.0f));
		// Lht
		else if(i == 2)
		{
			// handle internal light clamping, see `UnclampLighting`
			float Lht = DarkestLight + Color[i] * (1.0f - DarkestLight);
			str_format(aBuf, sizeof(aBuf), "%s: %.1f%% (%03d)", apLabels[i], Lht * 100.0f, round_to_int(Color[i] * 255.0f));
		}
		// Sat and Alpha
		else
			str_format(aBuf, sizeof(aBuf), "%s: %.1f%% (%03d)", apLabels[i], Color[i] * 100.0f, round_to_int(Color[i] * 255.0f));
		Ui()->DoLabel(&Label, aBuf, 12.0f, TEXTALIGN_ML);

		ColorRGBA HandleColor;
		Graphics()->TextureClear();
		Graphics()->TrianglesBegin();
		if(i == 0)
		{
			RenderHueRect(&Rail);
			HandleColor = color_cast<ColorRGBA>(ColorHSLA(Color.h, 1.0f, 0.5f, 1.0f));
		}
		else if(i == 1)
		{
			RenderSaturationRect(&Rail, color_cast<ColorRGBA>(ColorHSLA(Color.h, 1.0f, 0.5f, 1.0f)));
			HandleColor = color_cast<ColorRGBA>(ColorHSLA(Color.h, Color.s, 0.5f, 1.0f));
		}
		else if(i == 2)
		{
			RenderLightingRect(&Rail, color_cast<ColorRGBA>(ColorHSLA(Color.h, Color.s, 0.5f, 1.0f)));
			HandleColor = color_cast<ColorRGBA>(ColorHSLA(Color.h, Color.s, Color.l, 1.0f).UnclampLighting(DarkestLight));
		}
		else if(i == 3)
		{
			RenderAlphaRect(&Rail, color_cast<ColorRGBA>(ColorHSLA(Color.h, Color.s, Color.l, 1.0f).UnclampLighting(DarkestLight)));
			HandleColor = color_cast<ColorRGBA>(Color.UnclampLighting(DarkestLight));
		}
		Graphics()->TrianglesEnd();

		Color[i] = Ui()->DoScrollbarH(&((char *)pColor)[i], &Button, Color[i], &HandleColor);
	}

	if(OriginalColor != Color)
	{
		*pColor = Color.Pack(Alpha);
	}
	return PrevPackedColor != *pColor;
}

namespace
{
constexpr const char *PROFILES_FILE = "tclient_profiles.cfg";
constexpr const char *PROFILES_TEMP = "tclient_profiles.cfg.tmp";
constexpr size_t MAX_PROFILES_BYTES = 1024 * 1024;
}

void CMenus::OnConsoleInit()
{
	Console()->Register("add_profile", "i[body]i[feet]i[flag]i[emote]s[skin]s[name]s[clan]", CFGFLAG_CLIENT,
		[](IConsole::IResult *pResult, void *pUser) {
			auto *pSelf = static_cast<CMenus *>(pUser);
			pSelf->LoadTeeProfiles();
			CTeeProfile Profile;
			Profile.m_Body = pResult->GetInteger(0);
			Profile.m_Feet = pResult->GetInteger(1);
			Profile.m_Flag = pResult->GetInteger(2);
			Profile.m_Emote = pResult->GetInteger(3);
			Profile.m_Skin = pResult->GetString(4);
			Profile.m_Name = pResult->GetString(5);
			Profile.m_Clan = pResult->GetString(6);
			pSelf->m_vTeeProfiles.push_back(std::move(Profile));
		},
		this, "Add a profile");
}

void CMenus::LoadTeeProfiles()
{
	if(m_TeeProfilesLoaded)
		return;
	m_TeeProfilesLoaded = true;
	IOHANDLE File = Storage()->OpenFile(PROFILES_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;
	const auto Size = io_length(File);
	if(Size < 0 || static_cast<size_t>(Size) > MAX_PROFILES_BYTES)
	{
		io_close(File);
		m_TeeProfilesWritable = false;
		m_pTeeProfileStatus = "Could not read the profiles file";
		return;
	}
	std::string Text(Size, '\0');
	const bool Read = io_read(File, Text.data(), Text.size()) == Text.size();
	io_close(File);
	if(!Read)
	{
		m_TeeProfilesWritable = false;
		m_pTeeProfileStatus = "Could not read the profiles file";
		return;
	}
	std::istringstream Input(Text);
	std::string Line;
	while(std::getline(Input, Line))
	{
		std::istringstream Row(Line);
		std::string Command;
		Row >> Command;
		if(Command.empty() || Command.front() == '#')
			continue;
		CTeeProfile Profile;
		if(Command != "add_profile" || !(Row >> Profile.m_Body >> Profile.m_Feet >> Profile.m_Flag >> Profile.m_Emote >>
			std::quoted(Profile.m_Skin) >> std::quoted(Profile.m_Name) >> std::quoted(Profile.m_Clan)) ||
			(Row >> std::ws).peek() != std::char_traits<char>::eof())
		{
			m_TeeProfilesWritable = false;
			m_pTeeProfileStatus = "The profiles file contains an invalid entry";
			continue;
		}
		m_vTeeProfiles.push_back(std::move(Profile));
	}
}

bool CMenus::SaveTeeProfiles(std::vector<CTeeProfile> vProfiles)
{
	if(!m_TeeProfilesWritable)
		return false;
	std::ostringstream Output;
	for(const auto &Entry : vProfiles)
	{
		if(Entry.m_Skin.find_first_of("\r\n") != std::string::npos ||
			Entry.m_Name.find_first_of("\r\n") != std::string::npos ||
			Entry.m_Clan.find_first_of("\r\n") != std::string::npos)
		{
			m_pTeeProfileStatus = "Profile fields must fit on one line";
			return false;
		}
		Output << "add_profile " << Entry.m_Body << ' ' << Entry.m_Feet << ' ' << Entry.m_Flag << ' ' << Entry.m_Emote << ' '
		       << std::quoted(Entry.m_Skin) << ' ' << std::quoted(Entry.m_Name) << ' ' << std::quoted(Entry.m_Clan) << '\n';
	}
	const auto Text = Output.str();
	if(Text.size() > MAX_PROFILES_BYTES)
	{
		m_pTeeProfileStatus = "The profiles file is full";
		return false;
	}
	IOHANDLE File = Storage()->OpenFile(PROFILES_TEMP, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(File)
	{
		const bool Written = io_write(File, Text.data(), Text.size()) == Text.size();
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && Storage()->RenameFile(PROFILES_TEMP, PROFILES_FILE, IStorage::TYPE_SAVE))
		{
			m_vTeeProfiles = std::move(vProfiles);
			m_pTeeProfileStatus = nullptr;
			return true;
		}
		Storage()->RemoveFile(PROFILES_TEMP, IStorage::TYPE_SAVE);
	}
	m_pTeeProfileStatus = "Could not save the profiles file";
	return false;
}

void CMenus::RenderSettingsProfiles(CUIRect MainView)
{
	LoadTeeProfiles();
	CUIRect Preview, Options, Actions, Row, List, Footer;
	MainView.HSplitTop(140.0f, &Preview, &MainView);
	Preview.VSplitLeft(std::min(250.0f, Preview.w - 320.0f), &Preview, &Options);
	Options.VSplitLeft(20.0f, nullptr, &Options);
	Options.VSplitLeft(160.0f, &Options, &Actions);
	Actions.VSplitLeft(std::min(150.0f, Actions.w), &Actions, nullptr);
	MainView.HSplitTop(50.0f, &Row, &List);
	List.HSplitBottom(15.0f, &List, nullptr);
	MainView.HSplitBottom(25.0f, nullptr, &Footer);
	Footer.y += 15.0f;

	CUIRect Dummy, Colors;
	Row.HSplitTop(13.0f, nullptr, &Row);
	Row.HSplitTop(22.0f, &Row, nullptr);
	Row.VSplitLeft(100.0f, &Dummy, &Colors);
	Colors.VSplitLeft(150.0f, &Colors, nullptr);
	if(DoButton_CheckBox(&m_Dummy, Localize("Dummy"), m_Dummy, &Dummy))
	{
		m_Dummy = !m_Dummy;
		m_SkinListScrollToSelected = true;
	}

	auto &Skin = m_Dummy ? g_Config.m_ClDummySkin : g_Config.m_ClPlayerSkin;
	auto &Name = m_Dummy ? g_Config.m_ClDummyName : g_Config.m_PlayerName;
	auto &Clan = m_Dummy ? g_Config.m_ClDummyClan : g_Config.m_PlayerClan;
	auto &Flag = m_Dummy ? g_Config.m_ClDummyCountry : g_Config.m_PlayerCountry;
	auto &Emote = m_Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes;
	auto &UseColor = m_Dummy ? g_Config.m_ClDummyUseCustomColor : g_Config.m_ClPlayerUseCustomColor;
	auto &Body = m_Dummy ? g_Config.m_ClDummyColorBody : g_Config.m_ClPlayerColorBody;
	auto &Feet = m_Dummy ? g_Config.m_ClDummyColorFeet : g_Config.m_ClPlayerColorFeet;
	if(DoButton_CheckBox(&UseColor, Localize("Custom colors"), UseColor, &Colors))
	{
		UseColor ^= 1;
		SetNeedSendInfo();
	}

	const auto Filter = [&](int &Value, const char *pLabel) {
		Options.HSplitTop(22.0f, &Row, &Options);
		if(DoButton_CheckBox(&Value, pLabel, Value, &Row))
			Value ^= 1;
	};
	Filter(g_Config.m_ClProfileSkin, "Save/Load Skin");
	Filter(g_Config.m_ClProfileColors, "Save/Load Colors");
	Filter(g_Config.m_ClProfileEmote, "Save/Load Emote");
	Filter(g_Config.m_ClProfileName, "Save/Load Name");
	Filter(g_Config.m_ClProfileClan, "Save/Load Clan");
	Filter(g_Config.m_ClProfileFlag, "Save/Load Flag");

	// The color switch belongs to the tee. A profile stores the palette independently.
	const CTeeProfile Current{(int)Body, (int)Feet, Flag, Emote, Skin, Name, Clan};
	const bool Selected = m_SelectedTeeProfile >= 0 && m_SelectedTeeProfile < (int)m_vTeeProfiles.size();
	CTeeProfile After = Current;
	if(Selected)
	{
		const auto &Profile = m_vTeeProfiles[m_SelectedTeeProfile];
		if(g_Config.m_ClProfileSkin && !Profile.m_Skin.empty())
			After.m_Skin = Profile.m_Skin;
		if(g_Config.m_ClProfileName && !Profile.m_Name.empty())
			After.m_Name = Profile.m_Name;
		if(g_Config.m_ClProfileClan && !Profile.m_Clan.empty())
			After.m_Clan = Profile.m_Clan;
		if(g_Config.m_ClProfileFlag && Profile.m_Flag != -2)
			After.m_Flag = Profile.m_Flag;
		if(g_Config.m_ClProfileEmote && Profile.m_Emote >= 0)
			After.m_Emote = std::min(Profile.m_Emote, (int)EMOTE_BLINK);
		if(g_Config.m_ClProfileColors && Profile.m_Body != -1 && Profile.m_Feet != -1)
		{
			After.m_Body = Profile.m_Body;
			After.m_Feet = Profile.m_Feet;
		}
	}

	const auto DrawTee = [&](const CTeeProfile &Profile, vec2 Pos, bool Custom) {
		CTeeRenderInfo Info;
		Info.Apply(GameClient()->m_Skins.Find(Profile.m_Skin.empty() ? Skin : Profile.m_Skin.c_str()));
		Info.ApplyColors(Custom, Profile.m_Body, Profile.m_Feet);
		Info.m_Size = 50.0f;
		vec2 Offset;
		CRenderTools::GetRenderTeeOffsetToRenderedTee(CAnimState::GetIdle(), &Info, Offset);
		RenderTools()->RenderTee(CAnimState::GetIdle(), &Info, std::clamp(Profile.m_Emote, 0, (int)EMOTE_BLINK), vec2(1, 0), Pos + Offset);
	};
	const auto DrawFlag = [&](const CTeeProfile &Profile, float X, float Y) {
		if(Profile.m_Flag != -2)
			GameClient()->m_CountryFlags.Render(Profile.m_Flag, ColorRGBA(1, 1, 1, 1), X, Y, 40.0f, 20.0f);
	};
	const auto DrawPreview = [&](const CTeeProfile &Profile, const char *pTitle) {
		CUIRect Title, Area, Details;
		Preview.HSplitTop(10.0f, &Title, &Preview);
		Ui()->DoLabel(&Title, pTitle, 14.0f, TEXTALIGN_ML);
		Preview.HSplitTop(50.0f, &Area, &Preview);
		DrawTee(Profile, vec2(Area.x + 20, Area.y + 25), UseColor != 0);
		DrawFlag(Profile, Area.x + 46, Area.y + 15);
		Area.VSplitLeft(90.0f, nullptr, &Details);
		Details.y -= 5.0f;
		for(const auto &Label : {"Name: " + Profile.m_Name, "Clan: " + Profile.m_Clan, "Skin: " + Profile.m_Skin})
		{
			Details.HSplitTop(20.0f, &Row, &Details);
			Ui()->DoLabel(&Row, Label.c_str(), 15.0f, TEXTALIGN_ML);
		}
	};
	DrawPreview(Current, Localize("Your profile"));
	if(Selected)
	{
		Preview.HSplitTop(20.0f, nullptr, &Preview);
		DrawPreview(After, "After Load");
	}

	static CButtonContainer s_Load, s_Save, s_Delete, s_Override, s_File;
	Actions.HSplitTop(30.0f, &Row, &Actions);
	if(DoButton_Menu(&s_Load, Localize("Load"), 0, &Row) && Selected)
	{
		str_copy(Skin, After.m_Skin.c_str());
		str_copy(Name, After.m_Name.c_str());
		str_copy(Clan, After.m_Clan.c_str());
		Flag = After.m_Flag;
		Emote = After.m_Emote;
		Body = After.m_Body;
		Feet = After.m_Feet;
		m_SkinListScrollToSelected = true;
		SetNeedSendInfo();
	}
	Actions.HSplitTop(5.0f, nullptr, &Actions);
	Actions.HSplitTop(30.0f, &Row, &Actions);
	const bool Save = DoButton_Menu(&s_Save, Localize("Save"), 0, &Row);
	Actions.HSplitTop(5.0f, nullptr, &Actions);
	Actions.HSplitTop(22.0f, &Row, &Actions);
	if(DoButton_CheckBox(&m_EnableProfileDeleting, "Enable Deleting", m_EnableProfileDeleting, &Row))
		m_EnableProfileDeleting = !m_EnableProfileDeleting;
	bool Delete = false, Override = false;
	if(m_EnableProfileDeleting)
	{
		Actions.HSplitTop(5.0f, nullptr, &Actions);
		Actions.HSplitTop(28.0f, &Row, &Actions);
		Delete = DoButton_Menu(&s_Delete, Localize("Delete"), 0, &Row) && Selected;
		Actions.HSplitTop(5.0f, nullptr, &Actions);
		Actions.HSplitTop(28.0f, &Row, &Actions);
		Override = DoButton_Menu(&s_Override, Localize("Override"), 0, &Row) && Selected;
	}
	if(Save || Override || Delete)
	{
		auto vProfiles = m_vTeeProfiles;
		if(Delete)
			vProfiles.erase(vProfiles.begin() + m_SelectedTeeProfile);
		else
		{
			CTeeProfile Entry{g_Config.m_ClProfileColors ? (int)Body : -1, g_Config.m_ClProfileColors ? (int)Feet : -1,
				g_Config.m_ClProfileFlag ? Flag : -2, g_Config.m_ClProfileEmote ? Emote : -1,
				g_Config.m_ClProfileSkin ? Skin : "", g_Config.m_ClProfileName ? Name : "", g_Config.m_ClProfileClan ? Clan : ""};
			if(Save)
				vProfiles.push_back(std::move(Entry));
			else
				vProfiles[m_SelectedTeeProfile] = std::move(Entry);
		}
		if(SaveTeeProfiles(std::move(vProfiles)) && m_SelectedTeeProfile >= (int)m_vTeeProfiles.size())
			m_SelectedTeeProfile = -1;
	}

	static CListBox s_Profiles;
	s_Profiles.DoStart(50.0f, m_vTeeProfiles.size(), 4, 3, m_SelectedTeeProfile, &List);
	for(const auto &Profile : m_vTeeProfiles)
	{
		const auto Item = s_Profiles.DoNextItem(&Profile);
		if(!Item.m_Visible)
			continue;
		CUIRect Text = Item.m_Rect;
		DrawTee(Profile, vec2(Text.x + 30, Text.y + 25), UseColor != 0 && Profile.m_Body != -1 && Profile.m_Feet != -1);
		Text.VSplitLeft(55.0f, nullptr, &Text);
		if(Profile.m_Flag != -2)
		{
			DrawFlag(Profile, Text.x + (Text.w - 40) / 2, Text.y + 27);
			Text.h = 27.0f;
		}
		if(Profile.m_Name.empty() && Profile.m_Clan.empty())
			Ui()->DoLabel(&Text, Profile.m_Skin.c_str(), 12.0f, TEXTALIGN_MC);
		else
		{
			CUIRect Upper, Lower;
			Text.HSplitMid(&Upper, &Lower);
			Ui()->DoLabel(&Upper, Profile.m_Name.c_str(), 12.0f, TEXTALIGN_MC);
			Ui()->DoLabel(&Lower, Profile.m_Clan.c_str(), 12.0f, TEXTALIGN_MC);
		}
	}
	m_SelectedTeeProfile = s_Profiles.DoEnd();
	Footer.VSplitLeft(130.0f, &Row, &Footer);
	if(DoButton_Menu(&s_File, Localize("Profiles file"), 0, &Row) &&
		(Storage()->FileExists(PROFILES_FILE, IStorage::TYPE_SAVE) || SaveTeeProfiles(m_vTeeProfiles)))
	{
		char aPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, PROFILES_FILE, aPath, sizeof(aPath));
		Client()->ViewFile(aPath);
	}
	if(m_pTeeProfileStatus)
		Ui()->DoLabel(&Footer, Localize(m_pTeeProfileStatus), 12.0f, TEXTALIGN_MC);
}