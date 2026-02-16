#include <Core/Core.h>
#include <Common/Common.h>

using namespace Upp;

CONSOLE_APP_MAIN
{
	StdLogSetup(LOG_COUT|LOG_FILE);
	
	{
		OnlineAverageWindow1 av;
		av.SetPeriod(5);
		av.Add(1.0);
		av.Add(2.0);
		av.Add(3.0);
		av.Add(4.0);
		av.Add(5.0);
		ASSERT(av.GetMean() == 3.0);
		av.Add(6.0);
		ASSERT(av.GetMean() == 4.0);
	}
	
	{
		OnlineAverageWindow2 av;
		av.SetPeriod(2);
		av.Add(1.0, 10.0);
		av.Add(3.0, 20.0);
		ASSERT(av.GetMeanA() == 2.0);
		ASSERT(av.GetMeanB() == 15.0);
	}
	
	{
		OnlineVariance var;
		var.Add(10.0);
		var.Add(20.0);
		ASSERT(var.GetMean() == 15.0);
		ASSERT(var.GetVariance() == 50.0);
	}
	
	{
		SimpleDistribution dist;
		dist.Add(1.0);
		dist.Add(2.0);
		dist.Add(3.0);
		dist.Finish();
		ASSERT(dist.Limit(0.5) == 2.0);
	}
	
	LOG("Common tests passed!");
}
