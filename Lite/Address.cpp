#include "Address.h"

#include <afxinet.h>

CAddress::CAddress()
	: valid_(false)
	, port_(0)
{
}

CAddress::CAddress(const CString& url)
	: valid_(false)
	, port_(0)
{
	Parse(url);
}

bool CAddress::Parse(const CString& url)
{
	url_ = url;
	protocol_.Empty();
	user_.Empty();
	server_.Empty();
	path_.Empty();
	port_ = 0;

	int pos = url_.Find(_T("://"));
	if (pos < 0) {
		valid_ = false;
		return false;
	}
	protocol_ = url_.Left(pos).MakeLower();

	// Special handle for file. AfxParseURLEx has bugs unescaping.
	if (protocol_ == _T("file")) {
		TCHAR path[MAX_PATH];
		DWORD len = MAX_PATH;
		valid_ = S_OK == PathCreateFromUrl(url, path, &len, NULL);
		if (!valid_) {
			return false;
		}
		path[len] = 0;
		path_ = path;
	} else {
		CString pass;
		DWORD service;
		valid_ = 0 != AfxParseURLEx(url_, service, server_, path_, port_, user_, pass, 0);
	}
	return true;
}

CAddress::~CAddress()
{
}

CString CAddress::Description() const
{
	CString s;
	s.Format(_T("[CAddress protocol=%s user=%s server=%s port=%d path=%s url=%s]"),
		protocol_, user_, server_, port_, path_, url_);
	return s;
}

unsigned short CAddress::DefaultPort() const
{
	const CString& protocol = Protocol();
	if (protocol == "telnet" || protocol == "bbs")
		return 23;
	else if (protocol == "ssh")
		return 22;
	else if (protocol == "http" || protocol == "ws")
		return 80;
	else if (protocol == "https" || protocol == "wss")
		return 443;
	else
		return 0;
}
