#include "Overlook.h"

using namespace Overlook;

#define IMAGECLASS OverlookImg
#define IMAGEFILE <Overlook/Overlook.iml>
#include <Draw/iml_source.h>

namespace Config {
INI_BOOL(import_data, false, "Import historical data from CSV");
INI_BOOL(use_internet_m1_data, false, "Download M1 data from Internet");
INI_BOOL(wait_mt4, false, "Wait for MT4 to respond");
INI_BOOL(have_sys_signal, false, "Use system signal money management");
INI_BOOL(fixed_tplimit, false, "Use fixed take-profit level");
INI_STRING(arg_addr, "127.0.0.1", "Host address");
INI_INT(arg_port, 42000, "Host port");
INI_INT(start_time, 0, "Starting time");
INI_INT(server_port, 17001, "Server listening port");
INI_INT(server_max_sessions, 100, "Server max simultaneous client sessions");
INI_STRING(server_title, "Unnamed server", "Server title");

INI_BOOL(email_enable, false, "Enable email autochartist events");
INI_STRING(email_user, "", "Email username");
INI_STRING(email_pass, "", "Email password");
INI_STRING(email_server, "", "Email server");
INI_INT(email_port, 0, "Email port");
};



struct LoaderWindow : public TopWindow {
	typedef LoaderWindow CLASSNAME;
	ImageCtrl img;
	bool fail = false, finished = false;
	
	LoaderWindow() {
		FrameLess();
		Add(img.SizePos());
		SetRect(0,0,640,400);
		Title("Overlook Loader");
		Icon(OverlookImg::icon());
		img.SetImage(OverlookImg::overlook());
	}
	
	void Start() {
		Thread::Start([=] {
			
			if (Config::wait_mt4) {
				MetaTrader& mt = GetMetaTrader();
				while (true) {
					try {
						if (!mt.Init(Config::arg_addr, Config::arg_port))
							break;
					}
					catch (...) {
						Sleep(1000);
					}
				}
			}
			
			try {
				GetSystem().Init();
			}
			catch (::Overlook::UserExc e) {
				PromptOK(e);
				fail = true;
			}
			catch (Exc e) {
				PromptOK(e);
				fail = true;
			}
			catch (...) {
				PromptOK("Unknown error");
				fail = true;
			}
			
			finished = true;
			PostCallback(THISBACK(Close0));
		});
	}
	
	void Close0() {Close();}
};

void GenerateNets() {
	for(int i = 0; i < 10; i++) {
		String s;
		s << "AddNet(\"Net" << IntStr(i) << "\")";
		for(int j = 0; j < CommonSpreads().GetCount(); j++) {
			bool b = Random(2);
			s << ".Set(\"" << CommonSpreads().GetKey(j) << "\" + postfix, " << (b ? "-1" : "+1") << ")";
		}
		s << ";";
		
		LOG(s);
	}
}

GUI_APP_MAIN {
	//GenerateNets();
	WriteKeepalive();
	
	TestLockMacro();
	SetIniFile(GetOverlookFile("overlook.ini"));
	
	// Set persistent starting time
	if (Config::start_time == 0) {
		Time t = GetUtcTime();
		#ifndef flagSECONDS
		t -= 2*30*24*60*60;
		#else
		t -= 14*24*60*60;
		#endif
		t.hour = 0;
		t.minute = 0;
		t.second = 0;
		while (DayOfWeek(t) == 0) t -= 24*60*60;
		Config::start_time = t.Get() - Time(1970,1,1).Get();
		FileAppend fapp(GetOverlookFile("overlook.ini"));
		fapp.PutEol();
		fapp << "start_time=" << Config::start_time;
		fapp.PutEol();
	}
	
	String dl_symbols; // -dlsymbol subset for the histdata.com downloader
	const Vector<String>& args = CommandLine();
	// The pair-based scanner below only inspects args at even walk positions,
	// so a lone invocation (`Overlook.exe -import`, GetCount()==1) never ran
	// its body and the flag was silently ignored -- the process then booted as
	// full GUI (calendar history crawl + askbid polling) instead of importing.
	// Recognize the bare boolean flag here regardless of position parity.
	for(int i = 0; i < args.GetCount(); i++) {
		if (args[i] == "-import")
			Config::import_data = true;
	}
	for(int i = 1; i < args.GetCount(); i+=2) {
		const String& s = args[i-1];
		if (s == "-addr") {
			Config::arg_addr = args[i];
		}
		else if (s == "-dlsymbol") {
			dl_symbols = args[i];
		}
		else if (s == "-port") {
			Config::arg_port = ScanInt(args[i]);
		}
		else if (s == "-internetdata") {
			Config::use_internet_m1_data = ScanInt(args[i]);
		}
		else if (s == "-waitmt4") {
			Config::wait_mt4 = ScanInt(args[i]);
		}
		else if (s == "-import") {
			Config::import_data = true;
			i--; // -import doesn't take a value
		}
		else if (s == "-extremumtest") {
			TestExtremumCache();
			return;
		}
	}
	
	
	{
		LoaderWindow loader;
		loader.Start();
		loader.Run();
		while (!loader.finished) Sleep(100);
		if (loader.fail) return;
		
		if (Config::import_data) {
			// -internetdata 1 refreshes data/<SYMBOL>/*.zip from histdata.com
			// before the import consumes them (resume-safe: existing zips skip).
			if (Config::use_internet_m1_data) {
				HistDataDownloader dl;
				dl.SetFilter(dl_symbols);
				dl.DownloadAll();
			}
			HistoricalDataImport hdi;
			hdi.Import();
			// CLI modes must shut subsystems down explicitly: returning from
			// GUI_APP_MAIN without Deinit leaves System's job threads running
			// and the process hangs in at-exit thread joins.
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}

		// Download-only mode: -internetdata 1 without -import just fetches zips.
		if (Config::use_internet_m1_data) {
			HistDataDownloader dl;
			dl.SetFilter(dl_symbols);
			dl.DownloadAll();
			GetSystem().Deinit();
			Thread::ShutdownThreads();
			return;
		}
		
		#ifdef flagHAVE_NOTIFICATIONS
		Notification& n = GetNotification();
		n.SetImage(OverlookImg::icon());
		n.SetApp("Overlook");
		#endif
	}
	
	
	try {
		::Overlook::Overlook& ol = GetOverlook();
		ol.OpenMain();
		Ctrl::EventLoop();
		ol.Deinit();
	}
	catch (::Overlook::UserExc e) {
		PromptOK(e);
	}
	catch (Exc e) {
		PromptOK(e);
	}
	catch (::Overlook::ConfExc e) {
		PromptOK(e);
	}
	catch (...) {
		PromptOK("Unknown error");
	}
	
	GetSystem().Deinit();
	
	Thread::ShutdownThreads();
}

