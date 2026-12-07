#pragma once

#include "../Resource/resource.h"

class CImagePreviewPage : public CPropertyPage
{
public:
	CImagePreviewPage();

	enum { IDD = IDD_IMAGEPREVIEW };

protected:
	virtual BOOL OnInitDialog();
	virtual void OnOK();

	afx_msg void OnToggleOption();
	afx_msg void OnSelChangeList();
	afx_msg void OnAddDomain();
	afx_msg void OnDelDomain();
	afx_msg void OnResetDomains();

	DECLARE_MESSAGE_MAP()

private:
	void PopulateDomainList(LPCTSTR domains_csv);
	void UpdateUI();
};
