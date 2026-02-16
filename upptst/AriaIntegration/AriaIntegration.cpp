#include <Overlook/Overlook.h>
#include <Aria/Aria.h>

using namespace Upp;
using namespace Overlook;

CONSOLE_APP_MAIN
{
	StdLogSetup(LOG_COUT|LOG_FILE);
	
	Aria aria;
	LOG("Aria initialized");
	
	NewsScraper scraper(aria.GetNavigator(), aria.GetSiteManager());
	LOG("NewsScraper created");
	
	// Try to fetch news (mock or real if possible)
	// For this test, we just check if we can call methods
	// aria.GetNavigator().Navigate("https://www.google.com");
	
	LOG("Aria integration test finished");
}