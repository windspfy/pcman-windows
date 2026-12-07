#include "stdafx.h"
#include "pcman.h"
#include "ImagePreviewPage.h"
#include "AppConfig.h"
#include "ImagePreview.h"

#include <cctype>
#include <string>

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

CImagePreviewPage::CImagePreviewPage() : CPropertyPage(CImagePreviewPage::IDD)
{
}

BEGIN_MESSAGE_MAP(CImagePreviewPage, CPropertyPage)
	ON_BN_CLICKED(IDC_IMG_PREVIEW_ENABLE, OnToggleOption)
	ON_BN_CLICKED(IDC_IMG_PREVIEW_WHITELIST, OnToggleOption)
	ON_LBN_SELCHANGE(IDC_IMG_TRUSTED_LIST, OnSelChangeList)
	ON_BN_CLICKED(IDC_IMG_DOMAIN_ADD, OnAddDomain)
	ON_BN_CLICKED(IDC_IMG_DOMAIN_DEL, OnDelDomain)
	ON_BN_CLICKED(IDC_IMG_DOMAIN_RESET, OnResetDomains)
END_MESSAGE_MAP()

BOOL CImagePreviewPage::OnInitDialog()
{
	CPropertyPage::OnInitDialog();
	CheckDlgButton(IDC_IMG_PREVIEW_ENABLE, AppConfig.image_preview);
	CheckDlgButton(IDC_IMG_PREVIEW_WHITELIST, AppConfig.image_preview_whitelist_only);
	PopulateDomainList(AppConfig.image_preview_trusted_domains);
	UpdateUI();
	return TRUE;
}

void CImagePreviewPage::PopulateDomainList(LPCTSTR domains_csv)
{
	CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_IMG_TRUSTED_LIST));
	if (!list)
		return;
	list->ResetContent();

	const std::string src = (domains_csv && *domains_csv)
		? domains_csv
		: CImagePreview::DefaultTrustedDomains();
	size_t i = 0;
	while (i < src.size())
	{
		while (i < src.size() && (src[i] == ',' || std::isspace(static_cast<unsigned char>(src[i]))))
			++i;
		if (i >= src.size())
			break;
		size_t j = i;
		while (j < src.size() && src[j] != ',' && !std::isspace(static_cast<unsigned char>(src[j])))
			++j;
		const std::string domain = CImagePreview::NormalizeDomain(src.substr(i, j - i).c_str());
		if (!domain.empty() && list->FindStringExact(-1, domain.c_str()) == LB_ERR)
			list->AddString(domain.c_str());
		i = j;
	}
}

void CImagePreviewPage::UpdateUI()
{
	const BOOL enabled = IsDlgButtonChecked(IDC_IMG_PREVIEW_ENABLE) != 0;
	const BOOL whitelist = IsDlgButtonChecked(IDC_IMG_PREVIEW_WHITELIST) != 0;
	const BOOL list_enabled = enabled && whitelist;

	GetDlgItem(IDC_IMG_PREVIEW_WHITELIST)->EnableWindow(enabled);
	GetDlgItem(IDC_IMG_TRUSTED_LIST)->EnableWindow(list_enabled);
	GetDlgItem(IDC_IMG_DOMAIN_EDIT)->EnableWindow(list_enabled);
	GetDlgItem(IDC_IMG_DOMAIN_ADD)->EnableWindow(list_enabled);
	GetDlgItem(IDC_IMG_DOMAIN_RESET)->EnableWindow(list_enabled);

	CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_IMG_TRUSTED_LIST));
	const BOOL has_sel = list && list->GetCurSel() != LB_ERR;
	GetDlgItem(IDC_IMG_DOMAIN_DEL)->EnableWindow(list_enabled && has_sel);
}

void CImagePreviewPage::OnToggleOption()
{
	UpdateUI();
}

void CImagePreviewPage::OnSelChangeList()
{
	UpdateUI();
}

void CImagePreviewPage::OnAddDomain()
{
	CString raw;
	GetDlgItemText(IDC_IMG_DOMAIN_EDIT, raw);
	CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_IMG_TRUSTED_LIST));
	if (!list)
		return;

	const std::string src(raw);
	size_t i = 0;
	while (i < src.size())
	{
		while (i < src.size() && (src[i] == ',' || std::isspace(static_cast<unsigned char>(src[i]))))
			++i;
		if (i >= src.size())
			break;
		size_t j = i;
		while (j < src.size() && src[j] != ',' && !std::isspace(static_cast<unsigned char>(src[j])))
			++j;
		const std::string domain = CImagePreview::NormalizeDomain(src.substr(i, j - i).c_str());
		if (!domain.empty() && list->FindStringExact(-1, domain.c_str()) == LB_ERR)
		{
			const int idx = list->AddString(domain.c_str());
			if (idx != LB_ERR)
				list->SetCurSel(idx);
		}
		i = j;
	}

	SetDlgItemText(IDC_IMG_DOMAIN_EDIT, _T(""));
	UpdateUI();
}

void CImagePreviewPage::OnDelDomain()
{
	CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_IMG_TRUSTED_LIST));
	if (!list)
		return;
	const int sel = list->GetCurSel();
	if (sel != LB_ERR)
	{
		list->DeleteString(sel);
		const int count = list->GetCount();
		if (count > 0)
			list->SetCurSel(sel < count ? sel : count - 1);
	}
	UpdateUI();
}

void CImagePreviewPage::OnResetDomains()
{
	PopulateDomainList(CImagePreview::DefaultTrustedDomains());
	UpdateUI();
}

void CImagePreviewPage::OnOK()
{
	AppConfig.image_preview = IsDlgButtonChecked(IDC_IMG_PREVIEW_ENABLE) ? 1 : 0;
	AppConfig.image_preview_whitelist_only = IsDlgButtonChecked(IDC_IMG_PREVIEW_WHITELIST) ? 1 : 0;

	CString joined;
	CListBox* list = static_cast<CListBox*>(GetDlgItem(IDC_IMG_TRUSTED_LIST));
	if (list)
	{
		const int count = list->GetCount();
		for (int i = 0; i < count; ++i)
		{
			CString item;
			list->GetText(i, item);
			if (item.IsEmpty())
				continue;
			if (!joined.IsEmpty())
				joined += _T(",");
			joined += item;
		}
	}
	AppConfig.image_preview_trusted_domains = joined;

	CPropertyPage::OnOK();
}
